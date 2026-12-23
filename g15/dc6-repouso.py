#!/usr/bin/env python3
# A tela entra no DC6 (parada) antes e depois de um repouso comum? Sem sudo, sem apagar nada. Uso, com o Claude fechado:
#   python3 g15/dc6-repouso.py            espera 25 s, mede 30 s, dorme (acorde com uma tecla apos 1 min), espera 40 s, mede 30 s
#   python3 g15/dc6-repouso.py medir [s]  so uma medida, agora
import subprocess, re, sys, time, os
R = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PKGC = os.path.expanduser('~/hackintosh-g15/downloads/xegfx-build/testes/bin/pkgc')
def cmd(*a): return subprocess.run(a, capture_output=True, text=True).stdout
def ler():
    p = cmd('sysctl', '-n', 'debug.xefb_power_info')
    a, b = (int(x) for x in re.search(r'dc5 (\d+) dc6 (\d+)', p).groups())
    m = re.search(r'psr ctl \S+ status (\S+)', p)
    return a, b, int(cmd('sysctl', '-n', 'debug.xeaccel_iop_ok')), int(m[1], 16) >> 29 if m else -1, p
def medir(nome, s, f):
    pk = subprocess.Popen([PKGC, str(s)], stdout=subprocess.PIPE, text=True) if os.path.exists(PKGC) else None
    i = ler(); t0 = time.time(); psr = 0; n = 0
    while time.time() - t0 < s:
        time.sleep(1); psr += ler()[3] == 2; n += 1
    e = ler(); dt = time.time() - t0
    l = '%s %s: por segundo dc5 %.1f dc6 %.1f quadros %.1f | PSR ativa %d%%' % (time.strftime('%T'), nome, (e[0]-i[0])/dt, (e[1]-i[1])/dt, (e[2]-i[2])/dt, 100*psr/max(n, 1))
    if pk:
        v = dict(re.findall(r'(PKG_C\d+)_RES\S*\s.*?(\d+)\s*$', pk.communicate()[0], re.M)); tsc = float(cmd('sysctl', '-n', 'machdep.tsc.frequency') or 0)*s
        if tsc: l += ' | ' + ' '.join('%s %d%%' % (k.replace('PKG_C', 'PC'), 100*int(x)/tsc) for k, x in v.items() if int(x) > tsc/100)
    print(l, flush=True); f.write(l + '\n' + e[4].strip() + '\n'); f.flush()
os.makedirs(R + '/out/dc6', exist_ok=True); arq = R + '/out/dc6/' + time.strftime('%Y%m%d-%H%M%S') + '.txt'
with open(arq, 'w') as f:
    if sys.argv[1:2] == ['medir']: medir('agora', int(sys.argv[2]) if len(sys.argv) > 2 else 30, f)
    else:
        print('Feche o Claude agora (Cmd+Q) e nao mexa em mais nada. Medindo em 25 s.', flush=True); time.sleep(25)
        medir('antes do repouso', 30, f)
        print('O Mac vai dormir. Espere 1 minuto, acorde com uma tecla e nao mexa por 1 minuto e meio.', flush=True); time.sleep(3)
        cmd('pmset', 'sleepnow'); t = time.time(); dormiu = 0
        while time.time() - t < 240:
            a = time.time(); time.sleep(1)
            if time.time() - a > 6: dormiu = time.time() - a; break
        l = 'dormiu %d s' % dormiu if dormiu else 'NAO dormiu'; print(l, flush=True); f.write(l + '\n')
        time.sleep(40); medir('depois do repouso', 30, f)
print('gravado em', arq, '- pode abrir o Claude de novo')
