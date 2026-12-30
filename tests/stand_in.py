#!/usr/bin/env python3
"""Test only: a stand-in for Rokori's servers on this machine, with a made-up account. Nothing is passed on, except the public client settings.
Usage: stand_in.py FOLDER. The folder gets a throw-away certificate authority on first use; add FOLDER/ca.pem to the test copy's rx_root/data/assets/ssl/cacert.pem.
Any name and password sign in. EXPIRED=1 refuses every session.
PUBLIC=FOLDER2 also hands on questions for public avatar and shop data, without cookies, each once: the answers are kept in FOLDER2. The made-up account then
wears what user 1 wears."""
import asyncio, base64, hashlib, json, os, ssl, subprocess, sys, time, urllib.error, urllib.parse, urllib.request
D=os.path.join(sys.argv[1],''); os.makedirs(D,exist_ok=True)
if not os.path.exists(D+'s.pem'):
    x=lambda *a: subprocess.run(['openssl',*a],check=True,stderr=subprocess.DEVNULL); open(D+'ext','w').write('subjectAltName=DNS:rokori.com,DNS:*.rokori.com,DNS:*.api.rokori.com\n')
    x('req','-x509','-newkey','rsa:2048','-nodes','-days','30','-subj','/CN=RX local test CA','-keyout',D+'ca.key','-out',D+'ca.pem'); x('req','-newkey','rsa:2048','-nodes','-subj','/CN=rokori.com','-keyout',D+'s.key','-out',D+'s.csr')
    x('x509','-req','-in',D+'s.csr','-CA',D+'ca.pem','-CAkey',D+'ca.key','-CAcreateserial','-days','30','-extfile',D+'ext','-out',D+'s.pem')
P=urllib.parse.urlparse(os.environ['HTTPS_PROXY']); T=time.time(); seen={}
C=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); C.load_cert_chain(D+'s.pem',D+'s.key'); C.set_alpn_protocols(['http/1.1'])
def sni(d):
    try:
        i=43; i+=1+d[i]; i+=2+int.from_bytes(d[i:i+2],'big'); i+=1+d[i]; end=i+2+int.from_bytes(d[i:i+2],'big'); i+=2
        while i<end:
            t,n=int.from_bytes(d[i:i+2],'big'),int.from_bytes(d[i+2:i+4],'big')
            if t==0: return d[i+9:i+9+int.from_bytes(d[i+7:i+9],'big')].decode()
            i+=4+n
    except IndexError: pass
PUB=os.environ.get('PUBLIC'); CA=ssl.create_default_context(cafile=os.environ.get('SSL_CERT_FILE')); PUB and os.makedirs(PUB,exist_ok=True)
def public(method,host,path,body): # None: not public
    if not PUB or not (host.split('.')[0] in ('avatar','catalog','thumbnails','assetdelivery','itemconfiguration') or path.startswith(('/access-management/','/guac-v2/'))): return None
    for mine,theirs in (('/v1/avatar?','/v1/users/1/avatar'),('/v1/avatar/?','/v1/users/1/avatar'),('/v2/avatar/avatar?','/v2/avatar/users/1/avatar'),('/v1/avatar/thumbnail','')):
        if host.startswith('avatar.') and (path+'?').startswith(mine): path=theirs
    if not path: return None
    f=os.path.join(PUB,hashlib.sha1(f'{method} {host}{path} '.encode()+body).hexdigest()+'.json')
    if os.path.exists(f): d=json.load(open(f)); return d['code'],base64.b64decode(d['body'])
    h={'User-Agent':'Mozilla/5.0','Content-Type':'application/json','Accept':'application/json'}
    for _ in range(2):
        try:
            with urllib.request.urlopen(urllib.request.Request(f'https://{host}{path}',data=body if method=='POST' else None,headers=h,method=method),timeout=15,context=CA) as a: code,b=a.status,a.read(); break
        except urllib.error.HTTPError as e:
            code,b=e.code,e.read()
            if code==403 and e.headers.get('x-csrf-token') and 'x-csrf-token' not in h: h['x-csrf-token']=e.headers['x-csrf-token']; continue
            break
        except OSError as e: return 503,b'{}'
    json.dump({'code':code,'body':base64.b64encode(b).decode(),'asked':f'{method} {host}{path}'},open(f,'w')); return code,b
async def pipe(r,w):
    try:
        while (b:=await r.read(65536)): w.write(b); await w.drain()
    except OSError: pass
    finally: w.close()
L={"id":1,"locale":"en_us","name":"English(US)","nativeName":"English","language":{"id":41,"name":"English","nativeName":"English","languageCode":"en","isRightToLeft":False}}
def answer(host,path,cookies):
    if path.startswith('/v2/login'): return 200,{"user":{"id":987654321,"name":"tester_one","displayName":"Tester"},"isBanned":False}
    if path.startswith('/v1/locales/user-localization-locus'): return 200,{"signupAndLogin":L,"generalExperience":L,"ugc":L,"showRobloxTranslations":True}
    if path.startswith('/v1/users/authenticated'):
        if os.environ.get('EXPIRED') or not any('SECURITY' in c for c in cookies): return 401,{"errors":[{"code":0,"message":"Unauthorized"}]}
        return 200,{"id":987654321,"name":"tester_one","displayName":"Tester","isPremium":False,"countryCode":"US","ageBracket":0,"roles":[]}
    if PUB and path.startswith('/v1/avatar-inventory'): return 200,{"avatarInventoryItems":[],"nextPageToken":None}
    if path.startswith(('/user-settings-api/','/attribution/','/user-heartbeats-api/')): return 200,{}
    return 404,{"errors":[{"code":0,"message":"not in this test"}]}
SESSION='Set-Cookie: .ROBLOSECURITY=_|made-up-value-for-a-local-test|_0123456789ABCDEF; domain=.rokori.com; expires=Fri, 27 Dec 2030 00:00:00 GMT; path=/; secure; HttpOnly\r\n'
async def web(r,w):
    try:
        while True:
            h=(await r.readuntil(b'\r\n\r\n')).decode('latin1'); l=h.split('\r\n'); m,path,_=l[0].split(' ',2); H={k.lower():v for k,v in (x.split(': ',1) for x in l[1:] if ': ' in x)}
            sent=await r.readexactly(n) if (n:=int(H.get('content-length',0))) else b''
            host=H.get('host','?'); names=[c.split('=')[0].strip() for c in H.get('cookie','').split(';') if '=' in c]; got=await asyncio.get_running_loop().run_in_executor(None,public,m,host,path,sent) if PUB else None; code,body=answer(host,path,names); b=json.dumps(body).encode(); code,b=got or (code,b); k=(host,path.split('?')[0]); seen[k]=seen.get(k,0)+1
            if seen[k]<4 and "ecsv2" not in host: print(f'{time.time()-T:5.1f} {m} {host}{path[:200] if PUB else path.split("?")[0][:80]} cookies={names} -> {code} {len(b)}',flush=True)
            w.write(f'HTTP/1.1 {code} X\r\nContent-Type: application/json\r\nContent-Length: {len(b)}\r\nx-csrf-token: test\r\nSet-Cookie: RBXTestTracker=1; domain=.rokori.com; path=/\r\n{SESSION if path.startswith("/v2/login") else ""}\r\n'.encode()+b); await w.drain()
    except (OSError,asyncio.IncompleteReadError,ValueError): w.close()
async def front(r,w):
    try:
        h=await r.readexactly(5); d=h+await r.readexactly(int.from_bytes(h[3:5],'big')); host=sni(d)
        if not host: return w.close()
        if 'clientsettings' in host or (PUB and host.endswith('.rbxcdn.com')):
            pr,pw=await asyncio.open_connection(P.hostname,P.port); pw.write(f'CONNECT {host}:443 HTTP/1.1\r\nHost: {host}:443\r\n\r\n'.encode()); await pr.readuntil(b'\r\n\r\n')
        else: pr,pw=await asyncio.open_connection('127.0.0.1',4443)
        pw.write(d); await asyncio.gather(pipe(r,pw),pipe(pr,w))
    except (OSError,asyncio.IncompleteReadError): w.close()
async def main():
    a=await asyncio.start_server(web,'127.0.0.1',4443,ssl=C); b=await asyncio.start_server(front,'127.0.0.1',443); await asyncio.gather(a.serve_forever(),b.serve_forever())
asyncio.run(main())
