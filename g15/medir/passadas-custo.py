#!/usr/bin/env python3
# Onde vai o tempo de GPU de um registro de passadas (out/passadas-*.txt), por fase e por tipo de passada, por envio.
import re, sys, collections as C
R = re.compile(r'^(\S+) cb (\d+) pass (\d+) (\d+)x(\d+) fmt (\d+) gpu_us ([\d.]+) gap_us ([\d.]+) fs (\S+) (\S+) (\S+) (\S+) draws (\d+) load (\d) linear (\d) px (\d+).*?copies (\d+) kpx (\d+) disp (\d+) bars (\d+)')
F = C.defaultdict(list)
for l in open(sys.argv[1]):
    m = R.match(l)
    if m: F[m[1]].append((int(m[2]), int(m[4]), int(m[5]), int(m[6]), float(m[7]), float(m[8]), m[9:13] if False else (m[9], m[10], m[11], m[12]), int(m[13]), int(m[14]), int(m[15]), int(m[16]), int(m[17]), int(m[18]), int(m[20])))
for f, L in F.items():
    ncb = len({x[0] for x in L}); L2 = [x for x in L if '42bacb29' not in x[6]]; tot = sum(x[4] + x[5] for x in L)
    print(f'\n### {f}: {ncb} envios, {tot/ncb/1e3:.2f} ms por envio, {len(L)/ncb:.1f} passadas; sem o generico {sum(x[4]+x[5] for x in L2)/ncb/1e3:.2f} ms; intervalos {sum(x[5] for x in L)/ncb/1e3:.2f} ms')
    G = C.defaultdict(lambda: [0, 0.0, 0.0, 0, 0])
    for x in L2:
        a = x[1] * x[2]; t = 'tela' if a > 1.9e6 else 'grande' if a > 4e5 else 'media' if a > 4e4 else 'pequena'
        k = (t, 'linear' if x[9] else 'comum', 'le o alvo' if x[8] else 'limpa', 'fmt %d' % x[3])
        g = G[k]; g[0] += 1; g[1] += x[4]; g[2] += x[5]; g[3] += x[10]; g[4] += a
    for k, g in sorted(G.items(), key=lambda t: -t[1][1])[:9]:
        print(f'  {(g[1]+g[2])/ncb/1e3:5.2f} ms/envio  {g[0]/ncb:5.2f} passadas  {g[1]/g[0]:7.0f} us cada  {g[1]*1e3/max(g[3],1):5.2f} ns/px  pintado {g[3]/max(g[4],1):.2f}x  ' + ' '.join(k))
    S = C.defaultdict(lambda: [0, 0.0, 0])
    for x in L2: s = S[(x[1] if x[1] * x[2] > 4e5 else 0, x[6][:3], x[9], x[8])]; s[0] += 1; s[1] += x[4]; s[2] += x[10]
    print('  -- por conjunto de shaders')
    for k, s in sorted(S.items(), key=lambda t: -t[1][1])[:10]: print(f'  {s[1]/ncb/1e3:5.2f} ms/envio  {s[0]/ncb:5.2f}x  {s[1]/s[0]:7.0f} us  {s[1]*1e3/max(s[2],1):5.2f} ns/px  largura {k[0]} linear {k[2]} le {k[3]}  {" ".join(k[1])}')
