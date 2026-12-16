"""Airdrop credentials stay out of addresses: token only by POST, rotation that cannot lock anyone out,
the Telegram link code (never the token, owner only, expires, one use), and the payout ceiling."""
import json,os,re,socket,sqlite3,subprocess,tempfile,time
from pathlib import Path
import requests
root=Path(__file__).resolve().parents[2];site=root/'website'
ADDR=['FWPbFrwvRqpWTMDJAAeT3wAGsCUvERHyEAZJySDBDTKJJxr4q9gNStxSZghEAmtgvd49oySaDP9WGV1KVDeDXFBfM748KwK',
 'FYQvz5cy3RHYZ3r2Sdhah8d2uKkSCfLvFQh31TixpSkNfV2J63e92TKeXQUypJvULFHFp4KsdnUqva5MNBziDWYaSdg5S6v']
KEY='k'*40;NEWKEY='n'*40
with tempfile.TemporaryDirectory() as tmp:
 private=Path(tmp)
 def config(key=KEY,extra=''):
  (private/'airdrop-config.php').write_text(f"<?php return ['enabled'=>true,'pool_xmz'=>10,'ends_at'=>{int(time.time())+86400},'one_per_person'=>false,'max_per_ip'=>0,'admin_token'=>'{key}','pool_stats'=>'http://127.0.0.1:1/'{extra}];")
 config();env={**os.environ,'MONZERO_PRIVATE_DIR':tmp}
 def lib(code,ok=True):
  r=subprocess.run(['php','-d','opcache.enable=0','-r','require "'+str(site/'lib/airdrop.php')+'"; '+code],env=env,capture_output=True,text=True)
  assert (r.returncode==0)==ok,r.stdout+r.stderr;return r.stdout+r.stderr
 with socket.socket() as s:s.bind(('127.0.0.1',0));port=s.getsockname()[1]
 base=f'http://127.0.0.1:{port}/airdrop/';API=base+'api.php?action='
 server=subprocess.Popen(['php','-d','opcache.enable=0','-S',f'127.0.0.1:{port}','-t',str(site)],env=env,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
 try:
  for _ in range(100):
   try:
    with socket.create_connection(('127.0.0.1',port),timeout=.2):break
   except OSError:time.sleep(.1)
  post=lambda a,**b:requests.post(API+a,json=b)
  r=post('register',address=ADDR[0]).json();t=r['token'];code=r['status']['tg_code'];assert re.fullmatch('[0-9a-f]{32}',code) and code!=t
  # ?token= is never looked at: the same placeholder for a real and an unknown token
  real=requests.get(API+'status',params={'token':t});fake=requests.get(API+'status',params={'token':'0'*32})
  assert real.text==fake.text and 'Reload' in real.text and real.headers['Referrer-Policy']=='no-referrer'
  assert post('status',token=t).json()['status']['address'].startswith(ADDR[0][:8])
  for bad in ('0'*32,'zz',''):assert post('status',token=bad).status_code==404
  # Rotation: the same answer twice, the old token works until the new one is used, then never again
  n=post('rotate',token=t).json()['token'];assert n!=t and post('rotate',token=t).json()['token']==n
  assert post('status',token=t).status_code==200
  assert post('status',token=n).status_code==200
  assert post('status',token=t).status_code==404 and post('rotate',token=t).status_code==404
  assert requests.get(API+'rotate',params={'token':n}).status_code==404
  # Joining with someone's address proves nothing: no token, no Telegram code
  r=post('register',address=ADDR[0]).json();assert r=={'ok':True,'existing':True,'token':None},r   # nothing about the entry without its token
  # Telegram code: this entry only, expires, dead once linked; the dashboard token is not one
  find=lambda c,at=0:lib(f'$p=adParticipantByTelegramCode("{c}",time()+{at}); echo $p["id"] ?? 0;')
  code=post('status',token=n).json()['status']['tg_code']
  assert find(code)=='1' and find(code,3601)=='0' and find(n)=='0' and find('00000002'+code[8:])=='0'
  con=sqlite3.connect(private/'airdrop.sqlite');con.execute('UPDATE participants SET telegram_id=5 WHERE id=1');con.commit();assert find(code)=='0'
  # Key sessions: the cookie does not hold the key, and replacing the key ends them
  s=requests.Session();assert 'Signed in as' in s.post(base+'admin.php',data={'action':'keylogin','key':KEY}).text
  assert KEY not in s.cookies['ad_admin'] and 'Signed in as' in s.get(base+'admin.php').text
  assert 'Signed in as' not in requests.get(base+'admin.php',cookies={'ad_admin':s.cookies['ad_admin'][:-1]+('0' if s.cookies['ad_admin'][-1]!='0' else '1')}).text
  config(NEWKEY);assert 'Signed in as' not in s.get(base+'admin.php').text
  assert 'no longer accepted' in requests.get(base+'admin.php',params={'key':NEWKEY}).text
  # Payouts never exceed the budget, even when moderator rewards alone do
  assert requests.get(API+'config').json()['referral_cap']==12.5
  config(NEWKEY,f",'admin_reward_xmz'=>50,'admins'=>[['name'=>'m','token'=>'{'m'*24}','address'=>'{ADDR[1]}']]")
  con.execute("INSERT INTO submissions (participant_id,platform,url,status,points,created_at,reviewer) VALUES (1,'run_node','x','approved',400,0,'m')");con.commit()
  assert sum(p['atomic'] for p in json.loads(lib('echo json_encode(adFinalPayouts());')))==10*10**11
  print('airdrop credentials: ok')
 finally:server.terminate();server.wait()
