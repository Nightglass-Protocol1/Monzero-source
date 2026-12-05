"""Referral programme: unique visits through a referral link (never from the referrer's own network),
the referred participant's promo bonus, the referrer's share of a verified referee's tasks, the
referral-visit pool, the X tag tasks, the address -> link lookup and the public fund balance."""
import hashlib,hmac,json,os,secrets,socket,subprocess,tempfile,time
from pathlib import Path
import requests
root=Path(__file__).resolve().parents[2];site=root/'website'
ADDR=['FWPbFrwvRqpWTMDJAAeT3wAGsCUvERHyEAZJySDBDTKJJxr4q9gNStxSZghEAmtgvd49oySaDP9WGV1KVDeDXFBfM748KwK',
 'Fj4gs1bC1Wf82NWMYCm7gaifFntWiVDz83ZYNEVtwyUmSWxPAAM8Bjy4XwbK2k91Jq5VG3ndJLHrDhs2SoYPryYEBwWxL9J',
 'FQLhxULkbyx4886T7196doS9GPMzexD9gXpsZJDwVjeRVdFCSoHnv7KPbBeGpzJBzHRCAs9UxqeoyFQMYbqSWYTfJJCEnHf']
SECRET=secrets.token_hex(32)
dev=lambda:secrets.token_hex(16)
with tempfile.TemporaryDirectory() as tmp:
 private=Path(tmp)/'private';private.mkdir();(private/'airdrop-tick-secret').write_text(SECRET)
 def config(**kw):
  extra=''.join(f",'{k}'=>{v}" for k,v in kw.items())
  (private/'airdrop-config.php').write_text(f"<?php return ['enabled'=>true,'pool_xmz'=>8000,'ends_at'=>{int(time.time())+30*86400},'pool_stats'=>'http://127.0.0.1:1/x','trusted_proxies'=>['127.0.0.1/32'],'fund_address'=>'{ADDR[2]}'{extra}];\n")
 config()
 with socket.socket() as s:s.bind(('127.0.0.1',0));port=s.getsockname()[1]
 base=f'http://127.0.0.1:{port}';API=base+'/airdrop/api.php'
 env={**os.environ,'MONZERO_PRIVATE_DIR':str(private)}
 srv=subprocess.Popen(['php','-d','opcache.enable=0','-S',f'127.0.0.1:{port}','-t',str(site)],env=env,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
 try:
  for _ in range(100):
   try:
    with socket.create_connection(('127.0.0.1',port),timeout=.2):break
   except OSError:time.sleep(.1)
  H=lambda ip:{'X-Real-IP':ip}
  def lib(code):
   r=subprocess.run(['php','-d','opcache.enable=0','-r','require "'+str(site/'lib/airdrop.php')+'"; '+code],env=env,capture_output=True,text=True);assert r.returncode==0,r.stderr;return r.stdout
  def status(t,ip,d):return requests.get(API,params={'action':'status','token':t,'device':d},headers=H(ip)).json()['status']
  da,db=dev(),dev()

  # Referrer A joins; its link is found by address.
  ra=requests.post(API+'?action=register',json={'address':ADDR[0],'device':da},headers=H('198.51.100.1')).json();code=ra['ref_code'];ta=ra['token']
  assert requests.get(API,params={'action':'ref_link','address':ADDR[0]}).json()=={'joined':True,'ref_code':code}
  assert requests.get(API,params={'action':'ref_link','address':ADDR[1]}).json()=={'joined':False,'ref_code':None}

  # Visits: counted once per network, never from A's own network, never for an unknown code.
  visit=lambda ref,ip:requests.post(API+'?action=ref_visit',json={'ref':ref},headers=H(ip)).json()['counted']
  assert visit(code,'203.0.113.1') and not visit(code,'203.0.113.1') and visit(code,'203.0.113.2')
  assert not visit(code,'198.51.100.1') and not visit('ZZZZZZZZ','203.0.113.3') and not visit('bad','203.0.113.4')
  assert status(ta,'198.51.100.1',da)['ref_visits']==2

  # B joins through A's link and submits the new X tasks.
  rb=requests.post(API+'?action=register',json={'address':ADDR[1],'ref':code,'device':db},headers=H('203.0.113.1')).json();tb=rb['token']
  r=requests.post(API+'?action=submit',json={'token':tb,'task':'x_tag_friend','detail':'https://example.com/x','device':db},headers=H('203.0.113.1'));assert r.status_code==400
  for task in ('x_tag_friend','x_tag_exchange'):
   r=requests.post(API+'?action=submit',json={'token':tb,'task':task,'detail':'https://x.com/someone/status/1','device':db},headers=H('203.0.113.1'));assert r.status_code==200,r.text
  lib("foreach (adDb()->query(\"SELECT id FROM submissions\")->fetchAll() as $s) adReview((int)$s['id'], 'approve', 'owner');")
  st=status(tb,'203.0.113.1',db)
  assert st['referred'] and st['tasks']['x_tag_friend']=='approved' and st['task_earned']==2.0,st
  assert st['promo_bonus']==0.2 and st['earned']==2.2,st                      # +10% for joining through a link

  # A earns nothing from B until B is verified (Telegram or mining), then 0.5 flat + 5% of B's tasks.
  assert status(ta,'198.51.100.1',da)['referral_earned']==0
  lib(f"adAward((int)adDb()->query(\"SELECT id FROM participants WHERE address='{ADDR[1]}'\")->fetchColumn(), 'telegram');")
  st=status(tb,'203.0.113.1',db);assert st['task_earned']==4.0 and st['promo_bonus']==0.4,st   # wallet + telegram unlocked
  sa=status(ta,'198.51.100.1',da);assert sa['referral_earned']==0.7,sa                         # 0.5 + 5% of 4.0

  # Visit pool: shared by unique visits; off by default.
  assert sa['visit_earned']==0
  config(ref_visit_pool_xmz=10)
  sa=status(ta,'198.51.100.1',da);assert sa['visit_earned']==10.0 and sa['earned']==10.7,sa

  # Percentages are owner-set; 0 turns them off.
  config(promo_bonus_pct=0,ref_bonus_pct=0)
  assert status(tb,'203.0.113.1',db)['promo_bonus']==0 and status(ta,'198.51.100.1',da)['referral_earned']==0.5

  # Public fund: address from the config, balance from the signed tick.
  f=requests.get(API,params={'action':'fund'}).json();assert f['address']==ADDR[2] and f['balance_xmz'] is None,f
  body=json.dumps({'balances':{},'fund_balance_atomic':1234500000000}).encode();ts=str(int(time.time()));n=secrets.token_hex(16)
  sig=hmac.new(SECRET.encode(),f'{ts}\n{n}\n'.encode()+body,hashlib.sha256).hexdigest()
  assert requests.post(base+'/airdrop/tick.php',data=body,headers={'X-Airdrop-Timestamp':ts,'X-Airdrop-Nonce':n,'X-Airdrop-Signature':sig}).json()['ok']
  f=requests.get(API,params={'action':'fund'}).json();assert f['balance_xmz']==12.345 and f['updated_at'],f
  cfg=requests.get(API,params={'action':'config'}).json();assert cfg['fund_address']==ADDR[2] and 'x_tag_exchange' in cfg['rewards'],cfg
 finally:
  srv.terminate();srv.wait()
print('airdrop referrals: ok')
