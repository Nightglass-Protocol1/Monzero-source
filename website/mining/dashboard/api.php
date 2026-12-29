<?php
declare(strict_types=1);
require __DIR__.'/contract.php';
header('Content-Type: application/json; charset=utf-8');
header('Cache-Control: no-store');
header('X-Content-Type-Options: nosniff');
header('Referrer-Policy: no-referrer');
function dashboardReply(array $value,int $code=200): never {http_response_code($code);echo json_encode($value,JSON_UNESCAPED_SLASHES|JSON_INVALID_UTF8_SUBSTITUTE);exit;}
if(($_SERVER['REQUEST_METHOD'] ?? '')!=='POST'){header('Allow: POST');dashboardReply(['error'=>'POST required'],405);}
if(!empty($_GET))dashboardReply(['error'=>'Query parameters are not accepted'],400);
if(($_SERVER['HTTP_SEC_FETCH_SITE'] ?? 'same-origin')==='cross-site')dashboardReply(['error'=>'Same-origin requests required'],403);
$raw=file_get_contents('php://input',false,null,0,2049);
if(strlen($raw)>2048)dashboardReply(['error'=>'Request too large'],413);
$input=json_decode($raw,true);unset($raw);
if(!is_array($input) || count($input)!==1 || !poolLookupShape($input['address'] ?? null))dashboardReply(['error'=>'Enter an XMZ public mining address'],400);
$address=$input['address'];unset($input);
if(!function_exists('curl_init'))dashboardReply(['error'=>'Pool lookup temporarily unavailable'],503);
// Private, short-lived operational state only. No plain addresses or client IPs.
$directory=sys_get_temp_dir().'/monzero-pool-dashboard-v1';
if(!file_exists($directory))@mkdir($directory,0700);
if(!is_dir($directory) || is_link($directory) || (fileperms($directory)&0077)!==0)dashboardReply(['error'=>'Pool lookup temporarily unavailable'],503);
$path=$directory.'/state.json';
if(is_link($path))dashboardReply(['error'=>'Pool lookup temporarily unavailable'],503);
$file=@fopen($path,'c+');
if(!$file)dashboardReply(['error'=>'Pool lookup temporarily unavailable'],503);
if(!@chmod($path,0600))dashboardReply(['error'=>'Pool lookup temporarily unavailable'],503);
// The lock is held only while the counters and cache are read and written (milliseconds), never
// during the pool requests, so lookups at the same moment wait their turn instead of failing.
function dashboardLock($file): void {
    $until=microtime(true)+3;
    while(!flock($file,LOCK_EX|LOCK_NB)){if(microtime(true)>$until)dashboardReply(['error'=>'Pool lookup busy; retry shortly'],503);usleep(20000);}
}
function dashboardLoad($file): mixed {
    rewind($file);$bytes=stream_get_contents($file,2097153);
    if(strlen($bytes)>2097152)dashboardReply(['error'=>'Pool lookup temporarily unavailable'],503);
    return json_decode($bytes,true);
}
function dashboardSave($file,array $state): void {
    $bytes=json_encode($state,JSON_THROW_ON_ERROR);rewind($file);
    if(!ftruncate($file,0) || fwrite($file,$bytes)!==strlen($bytes) || !fflush($file))throw new RuntimeException('State unavailable');
}
dashboardLock($file);
$state=dashboardLoad($file);$now=time();
// Stable deployment secret comes from private configuration, never temp state.
$configuredKey=getenv('MONZERO_POOL_WORKER_LABEL_KEY');
$workerKey=is_string($configuredKey)&&preg_match('/\A[0-9a-f]{64}\z/',$configuredKey)?$configuredKey:null;
if(!is_array($state) || !is_string($state['salt'] ?? null) || ($state['window'] ?? 0)<$now-60)
    $state=['salt'=>bin2hex(random_bytes(32)),'window'=>$now,'total'=>0,'clients'=>[],'cache'=>[]];
unset($state['worker_key']); // remove temporary keys from earlier previews
$client=hash_hmac('sha256',(string)($_SERVER['REMOTE_ADDR'] ?? 'unknown'),$state['salt']);
if(($state['clients'][$client] ?? 0)>=10 || $state['total']>=60){flock($file,LOCK_UN);header('Retry-After: 60');dashboardReply(['error'=>'Lookup limit reached; retry in one minute'],429);}
$state['clients'][$client]=($state['clients'][$client] ?? 0)+1;$state['total']++;
try {
    dashboardSave($file,$state); // failures and cached responses count toward abuse limits
    $cached=$state['cache']['pools'] ?? null;
    flock($file,LOCK_UN);
    // Every pool is asked at the same moment. One counts from the first time it answers; after that
    // it is shown as not answering when it is down.
    $seenPath=$directory.'/pools-seen.json';
    $seen=is_link($seenPath)?[]:json_decode((string)@file_get_contents($seenPath),true);
    if(!is_array($seen))$seen=[];
    $fresh=is_array($cached) && ($cached['observed_at'] ?? 0)>$now-30 && is_array($cached['value'] ?? null)?$cached['value']:[];
    $requests=[];
    foreach(POOL_HOSTS as $host=>$_){
        $requests["$host miner"]="https://$host/api/miner?address=".rawurlencode($address);
        if(!isset($fresh[$host]))$requests["$host stats"]="https://$host/api/stats";
    }
    $answers=dashboardFetchAll($requests);unset($requests);
    $views=[];$rates=[];
    foreach(POOL_HOSTS as $host=>$_){
        $rawStats=$answers["$host stats"] ?? null;
        $stats=$fresh[$host] ?? ($rawStats===null?null:['config'=>['coin'=>$rawStats['config']['coin'] ?? null,'coinUnits'=>$rawStats['config']['coinUnits'] ?? null],
            'pool'=>['hashrate'=>poolNonnegative($rawStats['pool']['hashrate'] ?? null)]]);
        $view=null;
        if($stats!==null && ($answers["$host miner"] ?? null)!==null) {
            try {$view=poolMinerView($answers["$host miner"],$stats,$address,time(),$workerKey);$fresh[$host]=$stats;} catch(UnexpectedValueException) {}
        }
        if($view===null && $host!=='pool.monzero.org' && !in_array($host,$seen,true))continue;
        $views[$host]=$view;$rates[$host]=$stats['pool']['hashrate'] ?? null;
    }
    unset($answers);
    if(array_keys($views)!==$seen && !is_link($seenPath)){@file_put_contents($seenPath,json_encode(array_keys($views)),LOCK_EX);@chmod($seenPath,0600);}
    if(!is_array($cached) || ($cached['observed_at'] ?? 0)<=$now-30) {
        dashboardLock($file);   // store the fresh pool totals for the next 30 s of lookups
        $latest=dashboardLoad($file);
        if(is_array($latest) && is_string($latest['salt'] ?? null)){$latest['cache']=['pools'=>['observed_at'=>time(),'value'=>$fresh]];dashboardSave($file,$latest);}
        flock($file,LOCK_UN);
    }
    $view=poolCombinedView($views,$rates);$views=null;$miner=null;
    unset($address,$miner,$stats);
    dashboardReply($view);
} catch(Throwable $error) {
    // Never log request bodies, addresses or upstream response contents.
    dashboardReply(['error'=>'Pool lookup temporarily unavailable'],502);
}
// url per key => decoded answer, or null for one that failed. All at once, so a pool that is down
// costs its own wait only.
function dashboardFetchAll(array $urls): array {
    $multi=curl_multi_init();$handles=[];$bodies=[];
    foreach($urls as $key=>$url){
        $bodies[$key]='';$curl=curl_init($url);
        curl_setopt_array($curl,[CURLOPT_FOLLOWLOCATION=>false,CURLOPT_PROTOCOLS=>CURLPROTO_HTTPS,
            CURLOPT_CONNECTTIMEOUT=>3,CURLOPT_TIMEOUT=>7,CURLOPT_HTTPHEADER=>['Accept: application/json'],
            CURLOPT_WRITEFUNCTION=>static function($handle,string $chunk) use (&$bodies,$key): int {
                if(strlen($bodies[$key])+strlen($chunk)>262144)return 0;
                $bodies[$key].=$chunk;return strlen($chunk);
            }]);
        curl_multi_add_handle($multi,$curl);$handles[$key]=$curl;
    }
    do {$state=curl_multi_exec($multi,$running);if($running)curl_multi_select($multi,0.5);} while($running && $state===CURLM_OK);
    $failed=[];while($info=curl_multi_info_read($multi))if($info['result']!==CURLE_OK)$failed[]=$info['handle'];
    $answers=[];
    foreach($handles as $key=>$curl){
        $data=!in_array($curl,$failed,true) && curl_getinfo($curl,CURLINFO_RESPONSE_CODE)===200?json_decode($bodies[$key],true,64,JSON_BIGINT_AS_STRING):null;
        $answers[$key]=is_array($data)?$data:null;
        curl_multi_remove_handle($multi,$curl);curl_close($curl);
    }
    curl_multi_close($multi);
    return $answers;
}
