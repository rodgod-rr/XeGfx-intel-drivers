import socket,os,base64,json,struct,sys,time,urllib.request,subprocess,signal
nome,porta,extra=sys.argv[1],int(sys.argv[2]),sys.argv[3:]
d=__import__('os').path.dirname(__import__('os').path.abspath(__file__))
b='/Applications/Google Chrome.app/Contents/MacOS/Google Chrome'
p=subprocess.Popen([b,'--user-data-dir=/tmp/perfil-%s'%nome,'--remote-debugging-port=%d'%porta,'--no-first-run','--no-default-browser-check','--window-size=1100,700','--window-position=300,150','--app=file://%s/p.html'%d]+extra,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
try:
    for _ in range(60):
        try: v=json.load(urllib.request.urlopen('http://127.0.0.1:%d/json/version'%porta)); t=[x for x in json.load(urllib.request.urlopen('http://127.0.0.1:%d/json'%porta)) if x['type']=='page']; 
        except Exception: time.sleep(.25); continue
        if t: break
        time.sleep(.25)
    u=v['webSocketDebuggerUrl'].split(str(porta),1)[1]
    s=socket.create_connection(('127.0.0.1',porta)); s.sendall(('GET %s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n'%(u,porta,base64.b64encode(os.urandom(16)).decode())).encode())
    f=s.makefile('rb')
    while f.readline().strip(): pass
    n=0
    def cmd(m,**a):
        global n; n+=1; j=json.dumps({'id':n,'method':m,'params':a}).encode(); k=os.urandom(4)
        s.sendall(bytes([0x81])+(bytes([0x80|len(j)]) if len(j)<126 else bytes([0xfe])+struct.pack('>H',len(j)))+k+bytes(c^k[i%4] for i,c in enumerate(j)))
        while 1:
            h=f.read(2); L=h[1]&127
            if L==126: L=struct.unpack('>H',f.read(2))[0]
            elif L==127: L=struct.unpack('>Q',f.read(8))[0]
            r=json.loads(f.read(L))
            if r.get('id')==n: return r.get('result',r)
    w=cmd('Browser.getWindowForTarget',targetId=t[0]['id'])['windowId']; 
    try: g=cmd('SystemInfo.getInfo')['gpu']; print(nome,[x['deviceString'][:60] for x in g['devices']],g['featureStatus'].get('gpu_compositing'), g.get('auxAttributes',{}).get('glRenderer','')[:90])
    except Exception as e: print('info',e)
    time.sleep(1.5); R=subprocess.Popen(['screencapture','-x','-v','-V','7','/tmp/'+nome+'.mov'],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL); time.sleep(1.5)
    print(cmd('Browser.setWindowBounds',windowId=w,bounds={'windowState':'fullscreen'})); time.sleep(2.2)
    print(cmd('Browser.setWindowBounds',windowId=w,bounds={'windowState':'normal'})); R.wait()
finally:
    p.terminate(); p.wait()
