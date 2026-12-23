# Quanto do tempo de GPU vai em passadas iguais a uma anterior: python3 -I repetidas.py <passadas.txt ou nvmtl-passtime-N.log> [fases]
import sys, re, collections as C
R = re.compile(r"^(?:(\w+) )?cb (\d+) pass (\d+) (\S+) fmt \d+ gpu_us (\S+) gap_us (\S+) fs (\w+ \w+ \w+ \w+) draws (\d+) load (\d) linear (\d) px (\S+) .* id (\w+) (\w+)$")
D = C.defaultdict(list)
for l in open(sys.argv[1], errors="replace"):
    m = R.match(l.strip())
    if m: D[m[1] or "tudo"].append((int(m[2]), m[4], float(m[5]), int(m[8]), int(m[9]), int(m[11]), m[12], m[13], m[7].replace("00000000", "").strip()))
for f, L in D.items():
    g = sum(p[2] for p in L); cbs = sorted({p[0] for p in L}); pos = {c: i for i, c in enumerate(cbs)}
    print("== %s: %d envios, %d passadas, %.2f ms de GPU por envio" % (f, len(cbs), len(L), g / 1000 / len(cbs)))
    for nome, k in (("no maximo (supoe alvo repintado)", 6), ("no minimo (tudo conta)", 7)):
        ult = {}; mesmo = quadro = velho = 0.0; n = 0; T = C.defaultdict(lambda: [0, 0.0, 0, 0.0])
        for p in L:
            i = p[k]; a = T[p[1], p[8]]; a[2] += 1; a[3] += p[2]
            if i != "0" * 16 and i in ult and pos[p[0]] - pos[ult[i]] <= 8:
                n += 1; a[0] += 1; a[1] += p[2]
                if ult[i] == p[0]: mesmo += p[2]
                else: quadro += p[2]
            ult[i] = p[0]
        print("  %-34s repetidas %4d passadas = %4.1f%% do tempo (%.1f%% no mesmo envio, %.1f%% de envios anteriores)" % (nome, n, 100 * (mesmo + quadro) / max(g, 1), 100 * mesmo / max(g, 1), 100 * quadro / max(g, 1)))
    print("  sem numero: %.1f%% do tempo" % (100 * sum(p[2] for p in L if p[6] == "0" * 16) / max(g, 1)))
    for (tam, fs), a in sorted(T.items(), key=lambda x: -x[1][1])[:8]:
        if a[0]: print("    %-10s %4d de %4d repetidas, %5.1f%% do tempo total | %s" % (tam, a[0], a[2], 100 * a[1] / g, fs))
