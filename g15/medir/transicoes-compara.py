# Compara saidas do transicoes.sh:  python3 g15/medir/transicoes-compara.py out/transicoes-A.txt out/transicoes-B.txt
import re, sys
med = lambda v: (sorted(v)[(len(v) - 1) // 2] + sorted(v)[len(v) // 2]) / 2
for f in sys.argv[1:]:
    t = open(f).read(); print("==", t.split("\n")[0][11:19], re.search(r"xe-live \d+", t)[0], "|", re.search(r"up [^,]+", t)[0]); print("  ", re.search(r"parado: .*", t)[0])
    for k in ("entrar", "sair"):
        r = [tuple(map(float, x)) for x in re.findall(k + r" +\| +(\d+) q/s .*?maior (\d+) ms.*?tela mediana (\d+).*?GPU (\d+) MHz.*?WS (\d+)%.*?envios, (\d+) objetos e ([\d.]+) ms", t)]
        print("  %-6s q/s %.0f (%s) | buraco %.0f ms | entrega->tela %.0f | GPU %.0f MHz | WS %.0f%% | %.0f objetos, %.2f ms por envio" % (k, med([x[0] for x in r]), " ".join("%.0f" % x[0] for x in r), *[med([x[i] for x in r]) for i in range(1, 7)]))
    for k in ("minimizar", "restaurar", "maximizar", "reduzir"):
        m = re.search(k + r" +\| quadros em 0,6 s: ([\d ]+)\| .*?maior buraco ms: ([\d ]+)\|.*\n +WindowServer (\d+)%", t); v = list(map(int, m[1].split()))
        print("  %-9s %.0f q/s (%s em 0,6 s) | maiores buracos %s| WS %s%%" % (k, sum(v) / len(v) / .6, m[1].strip(), m[2], m[3]))
    print("  ", re.search(r"quadros perdidos.*", t)[0], "|", re.search(r"async_lost: \d+", t)[0])
