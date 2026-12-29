<?php
declare(strict_types=1);
// Read-only presentation contract. No RPC, wallet access or user-input logging.
function poolAtomic(mixed $value): ?string {
    if (is_int($value) && $value >= 0) return (string)$value;
    if (is_string($value) && preg_match('/\A(?:0|[1-9][0-9]{0,19})\z/D', $value)
        && (strlen($value)<20 || strcmp($value,'18446744073709551615')<=0)) return $value;
    return null;
}
function poolNonnegative(mixed $value): int|float|null {
    return (is_int($value) || is_float($value)) && is_finite((float)$value) && $value>=0 ? $value : null;
}
function poolLookupShape(mixed $value): bool {
    // Input boundary only: checksum validity is not implied. Never accept keys/seeds.
    return is_string($value) && in_array(strlen($value),[95,106],true)
        && preg_match('/\A[1-9A-HJ-NP-Za-km-z]+\z/D',$value)===1;
}
const POOL_HOSTS = ['pool.monzero.org' => 'Pool 1', 'pool2.monzero.org' => 'Pool 2', 'pool3.monzero.org' => 'Pool 3'];
// One view over every pool the address may have mined on. $views: host => poolMinerView, or null
// for a pool that did not answer. Same fields as a single pool's view, plus "pools" (each pool's
// part) and "complete" (false: a pool is missing from the sums).
function poolCombinedView(array $views, array $poolRates): array {
    $up=array_filter($views); if(!$up)throw new UnexpectedValueException('No pool answered');
    $sum=static function(string $key) use ($up): int|float|null {
        $values=array_column($up,$key); return in_array(null,$values,true)||count($values)!==count($up)?null:array_sum($values); };
    $atomic=static function(string $key) use ($up): ?string {
        $total=gmp_init(0);
        foreach($up as $v){if(!is_string($v[$key] ?? null))return null;$total=gmp_add($total,$v[$key]);}
        return poolAtomic(gmp_strval($total)); };
    $workers=[];$payments=[];$pools=[];
    foreach($views as $host=>$v){
        $pools[]=['name'=>POOL_HOSTS[$host],'host'=>$host,'online'=>$v!==null]+($v===null?[]:
            ['hashrate_hps'=>$v['hashrate_hps'],'active_workers'=>$v['active_workers'],'pending_atomic'=>$v['pending_atomic'],'paid_atomic'=>$v['paid_atomic']]);
        if($v===null)continue;
        if($v['workers']===null)$workers=null;
        elseif($workers!==null)foreach($v['workers'] as $w)$workers[]=['name'=>'Worker connection '.(count($workers)+1),'pool'=>POOL_HOSTS[$host]]+$w;
        if($v['payments']===null)$payments=null;
        elseif($payments!==null)foreach($v['payments'] as $p)$payments[]=$p+['pool'=>POOL_HOSTS[$host]];
    }
    if($payments!==null){usort($payments,static fn($a,$b)=>$b['timestamp']<=>$a['timestamp']);$payments=array_slice($payments,0,50);}
    $rate=$sum('hashrate_hps');
    $rates=array_intersect_key($poolRates,$up);$total=in_array(null,$rates,true)||count($rates)!==count($up)?null:array_sum($rates);
    return ['hashrate_hps'=>$rate,'pool_hashrate_hps'=>$total,
        'pool_share_percent'=>$rate!==null&&$total!==null&&$total>0&&$rate<=$total?$rate/$total*100:null,
        'pending_atomic'=>$atomic('pending_atomic'),'paid_atomic'=>$atomic('paid_atomic'),
        'workers'=>$workers,'active_workers'=>$workers===null?null:count($workers),'payments'=>$payments,
        'complete'=>count($up)===count($views),'pools'=>$pools]+reset($up);
}
function poolMinerView(array $miner, array $stats, string $address, int $observedAt, ?string $workerKey=null): array {
    if (isset($miner['error']) || ($miner['address'] ?? null)!==$address) throw new UnexpectedValueException('Unmatched miner response');
    if (($stats['config']['coin'] ?? null)!=='monzero' || ($stats['config']['coinUnits'] ?? null)!==100000000000)
        throw new UnexpectedValueException('Wrong pool denomination');
    $hashrate=poolNonnegative($miner['hashrate'] ?? null);
    $poolHashrate=poolNonnegative($stats['pool']['hashrate'] ?? null);
    $workers=null;
    if (isset($miner['workers']) && is_array($miner['workers']) && array_is_list($miner['workers'])) {
        if(count($miner['workers'])>1000) throw new UnexpectedValueException('Too many workers');
        $workers=[];
        foreach($miner['workers'] as $worker) {
            if (!is_array($worker) || !is_string($worker['name'] ?? null) || strlen($worker['name'])>256)
                throw new UnexpectedValueException('Invalid worker');
            if (($worker['online'] ?? true)===false) continue;   // the pool also lists rigs seen earlier
            $workers[]=['label_id'=>$workerKey===null?null:hash_hmac('sha256',$address."\0".$worker['name'],$workerKey),'name'=>'Worker connection '.(count($workers)+1),'share_difficulty'=>poolNonnegative($worker['difficulty'] ?? null)];
        }
    }
    $payments=null;
    if(isset($miner['payments']) && is_array($miner['payments']) && array_is_list($miner['payments'])) {
        if(count($miner['payments'])>50) throw new UnexpectedValueException('Too many payments');
        $payments=[];
        foreach($miner['payments'] as $payment) {
            if(!is_array($payment) || !is_string($payment['txid'] ?? null)
                || preg_match('/\A[0-9a-f]{64}\z/D',$payment['txid'])!==1
                || !is_int($payment['timestamp'] ?? null) || $payment['timestamp']<=0
                || poolAtomic($payment['amount'] ?? null)===null) throw new UnexpectedValueException('Invalid payment');
            $payments[]=['txid'=>$payment['txid'],'timestamp'=>$payment['timestamp'],
                'amount_atomic'=>poolAtomic($payment['amount']),'status'=>'pool-reported-sent','confirmations'=>null];
        }
    }
    return ['schema'=>'monzero-pool-miner-view-v1','source'=>'https://pool.monzero.org/',
        'observed_at'=>$observedAt,'upstream_generated_at'=>null,'hashrate_window_seconds'=>600,
        'hashrate_hps'=>$hashrate,'pool_hashrate_hps'=>$poolHashrate,
        'pool_share_percent'=>$hashrate!==null && $poolHashrate!==null && $poolHashrate>0 && $hashrate<=$poolHashrate
            ?$hashrate/$poolHashrate*100:null,
        'pending_atomic'=>poolAtomic($miner['pending'] ?? null),'paid_atomic'=>poolAtomic($miner['paid'] ?? null),
        'worker_labels_available'=>$workerKey!==null,'workers'=>$workers,'active_workers'=>$workers===null?null:count($workers),'payments'=>$payments,
        'accepted_shares'=>null,'rejected_shares'=>null,'worker_uptime'=>null,'hashrate_history'=>null,
        'limitations'=>['Hashrate is a ten-minute share-based estimate reported by the pool.',
            'Payments are reported sent by the pool; blockchain confirmations have not been verified.',
            'A zero response does not prove this address has previously mined.',
            'Share counts, worker uptime and historical hashrate are not supplied by this API.']];
}
