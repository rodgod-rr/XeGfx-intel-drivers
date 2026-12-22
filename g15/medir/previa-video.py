# Loja da Steam num Chrome de teste (perfil vazio): passa o mouse nos cartoes para abrir a previa em video e fotografa a janela.
#   previa-video.py <nome> <porta> <pasta de saida> [opcoes extras do Chrome]      variaveis NVMTL_* passam para o Chrome
import socket,os,base64,json,struct,sys,time,urllib.request,subprocess
nome,porta,saida,extra=sys.argv[1],int(sys.argv[2]),sys.argv[3],sys.argv[4:]
os.makedirs(saida,exist_ok=True); perfil=os.path.join(saida,'perfil')
url=os.environ.get('URL','https://store.steampowered.com/specials')
b='/Applications/Google Chrome.app/Contents/MacOS/Google Chrome'
p=subprocess.Popen([b,'--user-data-dir='+perfil,'--remote-debugging-port=%d'%porta,'--no-first-run','--no-default-browser-check','--window-size=1280,800','--window-position=300,120','--mute-audio','--disable-backgrounding-occluded-windows','--disable-renderer-backgrounding']+extra+[url],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
try:
    t=[]
    for _ in range(80):
        try:
            v=json.load(urllib.request.urlopen('http://127.0.0.1:%d/json/version'%porta))
            t=[x for x in json.load(urllib.request.urlopen('http://127.0.0.1:%d/json'%porta)) if x['type']=='page']
            if t: break
        except Exception: pass
        time.sleep(.25)
    def liga(u):
        u=u.split(str(porta),1)[1]
        s=socket.create_connection(('127.0.0.1',porta)); s.sendall(('GET %s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n'%(u,porta,base64.b64encode(os.urandom(16)).decode())).encode())
        f=s.makefile('rb')
        while f.readline().strip(): pass
        c=[0]
        def cmd(m,**a):
            c[0]+=1; j=json.dumps({'id':c[0],'method':m,'params':a}).encode(); k=os.urandom(4)
            s.sendall(bytes([0x81])+(bytes([0x80|len(j)]) if len(j)<126 else bytes([0xfe])+struct.pack('>H',len(j)))+k+bytes(x^k[i%4] for i,x in enumerate(j)))
            while 1:
                h=f.read(2); L=h[1]&127
                if L==126: L=struct.unpack('>H',f.read(2))[0]
                elif L==127: L=struct.unpack('>Q',f.read(8))[0]
                r=json.loads(f.read(L))
                if r.get('id')==c[0]: return r.get('result',r)
        return cmd
    nav=liga(v['webSocketDebuggerUrl']); pag=liga(t[0]['webSocketDebuggerUrl'])
    g=nav('SystemInfo.getInfo')['gpu']; print(nome,g.get('auxAttributes',{}).get('glRenderer','')[:80])
    js=lambda e: pag('Runtime.evaluate',expression=e,returnByValue=True).get('result',{}).get('value')
    time.sleep(6)
    for y in range(0,3200,400): js('scrollTo(0,%d)'%y); time.sleep(.25)
    js('scrollTo(0,%s)'%os.environ.get('Y','900')); time.sleep(2)
    alvos=js('''(()=>{const r=[];for(const e of document.querySelectorAll('a img')){const b=e.getBoundingClientRect();if(b.width>150&&b.height>70&&b.top>60&&b.bottom<innerHeight-20)r.push([b.x+b.width/2,b.y+b.height/2])}return r.slice(0,8)})()''') or []
    print('cartoes',len(alvos),js('document.title'))
    win=subprocess.run([os.path.join(os.path.dirname(os.path.abspath(__file__)),'../../out/janela-id'),str(p.pid)],capture_output=True,text=True).stdout.split()
    n=0
    def foto():
        global n; n+=1; subprocess.run(['screencapture','-x','-o','-l',win[0],'%s/f%02d.png'%(saida,n)])
    foto()
    for x,y in alvos:
        pag('Input.dispatchMouseEvent',type='mouseMoved',x=x-6,y=y-6); pag('Input.dispatchMouseEvent',type='mouseMoved',x=x,y=y)
        for _ in range(3): time.sleep(.5); foto()
    print('fotos',n,'videos',js("document.querySelectorAll('video').length"))
finally:
    p.terminate(); p.wait()
