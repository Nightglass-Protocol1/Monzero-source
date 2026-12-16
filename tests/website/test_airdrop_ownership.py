"""Airdrop entries belong to whoever can sign for the address (MON-DEX-CHAIN-03): an owner locked out by
somebody who entered the address first gets it back with a wallet signature, the other person loses
it, and a signature works once, for one address, for an hour. Subaddresses are refused for new
entries, and one network can only make a few entries a day."""
import json,os,secrets,socket,sqlite3,subprocess,tempfile,time
from pathlib import Path
import requests
root=Path(__file__).resolve().parents[2];site=root/'website'
# Made by monzero-wallet-cli (v1.3.10 core) with a throwaway wallet
REAL='FRXFCkST3nTHexLGrHoVr3Tr1cypGZRhXHDxiwbEiH7p2cZgVTjSNhfCtn8vtGNvetFGHLSZU7dH934ckFgKuh5hVH7LSNt'
REAL_MSG='Monzero airdrop: I own this address. Code 0123456789abcdef'
REAL_SIG='SigV27zxgyauAVvP7SpzDnBm6VhHocC1ip9EBv8ANXm6xPTnuhUFb2tAJnRChwK3Cvg7MFcakFvvqmPryE5Bdo96LvwNJ'
SUB='FkDauLfSMKfbr5QrTTyVaKRdS2XUb4nGhjKUPBsPdYmX7ipHLW59xgHe456VVHocCgQYNKQ5av3viPiTx35bA3rWAFG8WGt'
# A test wallet in PHP: address from a seed, and signing
WALLET=r'''
function b58(string $b): string { $o=''; foreach (str_split($b, 8) as $c) { $v=gmp_import($c,1,GMP_MSW_FIRST|GMP_BIG_ENDIAN); $s='';
  while (gmp_cmp($v,0)>0) { $s=XMZ_BASE58[gmp_intval(gmp_mod($v,58))].$s; $v=gmp_div_q($v,58); } $o.=str_pad($s,[0,2,3,5,6,7,9,10,11][strlen($c)],XMZ_BASE58[0],STR_PAD_LEFT); } return $o; }
function L() { return gmp_add(gmp_pow(2,252), gmp_init('27742317777372353535851937790883648493')); }
function num($b) { return gmp_import(strrev($b),1,GMP_MSW_FIRST|GMP_BIG_ENDIAN); }
function le($n) { return strrev(str_pad(gmp_export($n,1,GMP_MSW_FIRST|GMP_BIG_ENDIAN),32,"\\0",STR_PAD_LEFT)); }
function G() { return xmzPointDecode("\\x58".str_repeat("\\x66",31)); }
function skey($s) { return gmp_mod(num(hash('sha256',$s,true)), L()); }
function pubkey($k) { return xmzPointEncode(xmzPointMul($k, G())); }
function addr($s) { $b=chr(86).pubkey(skey("s$s")).pubkey(skey("v$s")); return b58($b.substr(xmzKeccak256($b),0,4)); }
function sign($s,$m) { $S=pubkey(skey("s$s")); $h=xmzKeccak256("MonzeroMessageSignature\\0".$S.pubkey(skey("v$s"))."\\0".chr(strlen($m)).$m); $k=skey("k".$m);
  $c=gmp_mod(num(xmzKeccak256($h.$S.pubkey($k))),L()); return 'SigV2'.b58(le($c).le(gmp_mod(gmp_sub($k,gmp_mul($c,skey("s$s"))),L()))); }
'''.replace(chr(92)*2,chr(92))
dev=lambda:secrets.token_hex(16)
with tempfile.TemporaryDirectory() as tmp:
 private=Path(tmp)/'private';private.mkdir()
 (private/'airdrop-config.php').write_text(f"<?php return ['enabled'=>true,'pool_xmz'=>8000,'ends_at'=>{int(time.time())+30*86400},'pool_stats'=>'http://127.0.0.1:1/x','trusted_proxies'=>['127.0.0.1/32']];\n")
 env={**os.environ,'MONZERO_PRIVATE_DIR':str(private)}
 wallet=Path(tmp)/'wallet.php';wallet.write_text('<?php require "'+str(site/'lib/airdrop.php')+'";'+WALLET+'$a=json_decode(stream_get_contents(STDIN),true);$f=array_shift($a);echo json_encode($f(...$a));')
 def php(f,*a):
  r=subprocess.run(['php','-d','opcache.enable=0',str(wallet)],input=json.dumps([f,*a]),env=env,capture_output=True,text=True);assert r.returncode==0,r.stderr+r.stdout;return json.loads(r.stdout)
 # Signatures of the real wallet
 assert php('xmzVerifyMessage',REAL,REAL_MSG,REAL_SIG) is True
 A,B=php('addr','alice'),php('addr','bob')
 for a,m,s in((REAL,REAL_MSG+'0',REAL_SIG),(A,REAL_MSG,REAL_SIG),(REAL,REAL_MSG,REAL_SIG[:-1]+'K'),(REAL,REAL_MSG,'SigV1'+REAL_SIG[5:]),(REAL,REAL_MSG,''),(REAL,REAL_MSG,'SigV2'),(REAL,REAL_MSG,'SigV2'+'1'*88)):
  assert php('xmzVerifyMessage',a,m,s) is False,(a,m,s)
 with socket.socket() as s:s.bind(('127.0.0.1',0));port=s.getsockname()[1]
 API=f'http://127.0.0.1:{port}/airdrop/api.php?action='
 srv=subprocess.Popen(['php','-d','opcache.enable=0','-S',f'127.0.0.1:{port}','-t',str(site)],env=env,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
 try:
  for _ in range(100):
   try:
    with socket.create_connection(('127.0.0.1',port),timeout=.2):break
   except OSError:time.sleep(.1)
  post=lambda act,ip='198.51.100.1',**b:requests.post(API+act,json=b,headers={'X-Real-IP':ip})
  thief,home=dev(),dev()
  # A thief with an older entry registers Alice's address first
  assert post('register',ip='203.0.113.1',address=B,device=thief).status_code==200
  stolen=post('register',ip='203.0.113.1',address=A,device=dev()).json()['token'];assert stolen
  # ... and links their own Telegram account to it, keeping a second linking code for later
  tid=lambda:sqlite3.connect(private/'airdrop.sqlite').execute('SELECT telegram_id FROM participants WHERE address=?',(A,)).fetchone()[0]
  code=post('status',token=stolen).json()['status']['tg_code'];pid=int(code[:8],16)
  con=sqlite3.connect(private/'airdrop.sqlite');con.execute('UPDATE participants SET telegram_id=666 WHERE id=?',(pid,));con.commit();con.close();php('adAward',pid,'telegram')
  r=post('register',address=A,device=home).json();assert r=={'ok':True,'existing':True,'token':None},r   # no progress shown either
  # Alice signs and gets it; the thief's token is dead and the thief's browser no longer counts
  m=post('prove_start',address=A).json()['message'];sig=php('sign','alice',m)
  assert post('prove',address=A,message=m,signature=php('sign','bob',m)).status_code==400
  assert post('prove',address=B,message=m,signature=sig).status_code==400
  r=post('prove',address=A,message=m,signature=sig,device=home)
  assert r.status_code==200,r.text;mine=r.json()['token']
  # The stranger's Telegram account is gone from the entry, and so is the code they kept
  assert tid() is None,'a stranger\'s Telegram account stays linked to the owner\'s entry'
  assert r.json()['status']['tasks']['telegram']=='todo' and php('adParticipantByTelegramCode',code) is None
  assert php('adParticipantByTelegramCode',r.json()['status']['tg_code'])['id']==pid
  # Proving it again later (a new device) keeps the owner's own Telegram account
  con=sqlite3.connect(private/'airdrop.sqlite');con.execute('UPDATE participants SET telegram_id=7 WHERE id=?',(pid,));con.commit();con.close();php('adAward',pid,'telegram')
  time.sleep(1.1);m=post('prove_start',address=A).json()['message'];sig=php('sign','alice',m);r=post('prove',address=A,message=m,signature=sig,device=home);mine=r.json()['token']
  assert tid()==7 and r.json()['status']['tasks']['telegram']=='done'
  assert post('status',token=stolen).status_code==404 and post('status',token=mine,device=home).status_code==200
  r=post('prove',address=A,message=m,signature=sig);assert r.status_code==400 and 'already used' in r.json()['error'],r.text
  assert not post('status',token=mine,device=home).json()['status']['disqualified']
  # An expired message, and a made-up code
  old=php('adProofMessage',A,int(time.time())-3700);assert 'expired' in post('prove',address=A,message=old,signature=php('sign','alice',old)).json()['error']
  fake=m[:-1]+('0' if m[-1]!='0' else '1');assert 'expired' in post('prove',address=A,message=fake,signature=php('sign','alice',fake)).json()['error']
  # Proving an address that has no entry yet joins with it
  C=php('addr','carol');m=post('prove_start',address=C).json()['message']
  r=post('prove',ip='192.0.2.9',address=C,message=m,signature=php('sign','carol',m),device=dev());assert r.status_code==200 and r.json()['token'],r.text
  # Subaddresses are refused
  r=post('register',ip='192.0.2.10',address=SUB,device=dev());assert r.status_code==400 and 'primary address' in r.json()['error'],r.text
  # Five entries a day per network; an IPv6 /64 is one network; others are not affected
  codes=[post('register',ip=f'2001:db8:1:2::{i:x}',address=php('addr',f'v6{i}'),device=dev()).status_code for i in range(1,8)]
  assert codes==[200]*5+[400]*2,codes
  assert post('register',ip='2001:db8:1:3::1',address=php('addr','other'),device=dev()).status_code==200
  # Guessing is limited
  codes=[post('prove',ip='192.0.2.77',address=A,message=m,signature='SigV2x').status_code for _ in range(22)];assert codes==[400]*20+[429]*2,codes
  print('airdrop ownership: ok')
 finally:
  srv.terminate();srv.wait()
