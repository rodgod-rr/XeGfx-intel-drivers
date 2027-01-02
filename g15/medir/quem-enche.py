#!/usr/bin/env python3
# Quanto da GPU cada programa aberto ocupa, para achar quem a enche: le os contadores do driver a cada segundo e anota o que esta aberto.
#   python3 -I g15/medir/quem-enche.py [segundos]     (sem sudo; abra um programa de cada vez; termina sozinho)
import re, subprocess, sys, time
ALVOS = {'jogo': 'hollow_knight.app', 'chrome': 'Google Chrome.app/Contents/MacOS', 'safari': 'Safari.app/Contents/MacOS/Safari', 'claude': 'Claude.app/Contents/MacOS'}
def sai(c):
    try: return subprocess.run(c, capture_output=True, text=True, timeout=10).stdout
    except subprocess.TimeoutExpired: return ''
def busy():
    n = dict((k, int(v)) for k, v in re.findall(r'(now|render|copy|video|compute) (\d+)', sai(['sysctl', '-n', 'debug.xegfx_busy'])))
    return n.get('now', 0), n.get('render', 0), n.get('video', 0), n.get('compute', 0)
def main():
    fim = time.time() + int(sys.argv[1]) if len(sys.argv) > 1 else time.time() + 180
    soma = {}; a = busy()
    while time.time() < fim:
        time.sleep(1); b = busy(); d = max(1, b[0] - a[0]); r, v, c = (100 * (b[i] - a[i]) / d for i in (1, 2, 3)); a = b
        p = sai(['ps', '-Axo', 'pcpu=,command=']).split('\n'); ab = [k for k, x in ALVOS.items() if k != 'claude' and any(x in l for l in p)]
        ws = sum(float(l.split()[0].replace(',', '.')) for l in p if 'WindowServer -daemon' in l or l.endswith('/WindowServer'))
        f = re.search(r'act (\d+)', sai(['sysctl', '-n', 'debug.xegfx_freq'])); k = '+'.join(ab) or 'nada aberto'
        soma.setdefault(k, []).append((r, v, c, int(f[1]) if f else 0, ws))
        print(time.strftime('%H:%M:%S'), f'{k:<22} desenho {r:5.1f}%  video {v:4.1f}%  calculo {c:4.1f}%  relogio {soma[k][-1][3]:4d}  WindowServer {ws:5.1f}%', flush=True)
    print()
    for k, x in soma.items():
        m = [sum(i[j] for i in x) / len(x) for j in range(5)]
        print(f'{k:<22} {len(x):4d} s  desenho {m[0]:5.1f}%  video {m[1]:4.1f}%  calculo {m[2]:4.1f}%  relogio {m[3]:5.0f}  WindowServer {m[4]:5.1f}%')
if __name__ == '__main__': main()
