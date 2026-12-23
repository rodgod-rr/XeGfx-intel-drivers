#!/usr/bin/env python3
# CPU com o video tocando, sem sudo: por processo, por composicao da tela e dentro do nosso envio no kernel. cpu-video.py [segundos] [rodadas]
import subprocess,re,time,sys
T=int(sys.argv[1]) if len(sys.argv)>1 else 15; N=int(sys.argv[2]) if len(sys.argv)>2 else 1
s=lambda k:subprocess.run(['sysctl','-n',k],capture_output=True,text=True).stdout
def g():
    t=s('debug.xegfx_eb'); d={k:int(v) for k,v in re.findall(r'(\w+) us (\d+)',t)}; d.update({k:int(v) for k,v in re.findall(r'(calls|bufs|binds) (\d+)',t)})
    d['comp']=int(s('debug.xeaccel_iop_ok')); d['video']=int(s('debug.xegfx_busy').split()[7]); return d
def cpu():
    r={}
    for l in subprocess.run(['ps','-Ao','pid,time,comm'],capture_output=True,text=True).stdout.split('\n')[1:]:
        m=re.match(r'\s*(\d+)\s+([\d:.]+)\s+(.*)',l)
        if m: r[m[1]]=(sum(float(x)*60**i for i,x in enumerate(reversed(m[2].split(':')))),m[3].split('/')[-1])
    return r
for i in range(N):
    a,ca,t=g(),cpu(),time.time(); time.sleep(T); b,cb=g(),cpu(); t=time.time()-t; c=b['calls']-a['calls']; f=(b['comp']-a['comp'])/t
    r=sorted(((cb[p][0]-ca[p][0],cb[p][1]) for p in cb if p in ca),reverse=True); ws=[d for d,n in r if n=='WindowServer'][0]
    top=[k for k in b if k not in('calls','bufs','binds','comp','video') and k[:2] not in('r_','v_')]
    print('comp/s %.0f | WindowServer %.0f%% = %.2f ms de CPU por composicao | envios/s %.0f, objetos %.0f, kernel %.1f%% | decod %.0f%% | %s'%(f,ws/t*100,ws/t/f*1000,c/t,(b['bufs']-a['bufs'])/c,sum(b[k]-a[k] for k in top)/t/1e4,(b['video']-a['video'])/1e7/t,', '.join('%s %.0f'%(n[-18:],d/t*100) for d,n in r[:6] if n!='WindowServer')),flush=True)
