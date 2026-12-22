# GPU do WindowServer por quadro e por alvo, em duas gravacoes do tela-cheia-gpu.sh:
#   python3 g15/medir/passadas-compara.py [fase=sair] out/passadas-A.txt:segundos_cobertos:quadros_por_s out/passadas-B.txt:s:q
import sys, collections as C
fase, *arqs = sys.argv[1:]; R = []
for a in arqs:
    f, s, q = a.split(":"); quadros = float(s) * float(q); g = C.Counter(); n = C.Counter(); cbs = set()
    for l in open(f):
        w = l.split()
        if w[0] != fase or len(w) < 27: continue
        cbs.add(w[2]); x, y = map(int, w[5].split("x")); area = x * y
        if (x, y) in ((1920, 1080),): k = "tela 1920x1080 " + ("comum" if w[22] == "0" else "linear")
        elif area >= 200000: k = w[5]
        else: k = "pequenas"
        g[k] += float(w[9]); n[k] += 1; g["espera entre passadas"] += float(w[11])
    R.append((f, quadros, g, n, len(cbs)))
for f, quadros, g, n, e in R: print("%s: %.0f quadros, %.2f envios e %.1f ms de GPU por quadro" % (f, quadros, e / quadros, sum(g.values()) / 1000 / quadros))
ks = sorted(set().union(*[r[2] for r in R]), key=lambda k: -max(r[2][k] / r[1] for r in R))
for k in ks[:16]: print("%-24s" % k, " | ".join("%5.2f ms %5.2f passadas" % (r[2][k] / 1000 / r[1], r[3][k] / r[1]) for r in R))
