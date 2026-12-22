#!/bin/bash
# Custo de cada envio a GPU no kernel, do sistema todo, durante N segundos (padrao 20). Sem sudo.
a=$(sysctl -n debug.xegfx_eb); sleep "${1:-20}"; b=$(sysctl -n debug.xegfx_eb)
python3 -I - "$a" "$b" <<'P'
import re, sys
f = ("lookup", "reloc", "submit", "release")
def g(s): return [int(re.search(r"%s (\d+)" % k, s)[1]) for k in ("calls", "bufs")] + [int(re.search(k + r" us (\d+)", s)[1]) for k in f]
v = [y - x for x, y in zip(*map(g, sys.argv[1:3]))]; u = sum(v[2:])
if not v[0]: sys.exit("nenhum envio")
print("%d envios, %.0f objetos, %.0f us/envio, %.2f us/objeto (%s)" % (v[0], v[1] / v[0], u / v[0], u / v[1], ", ".join("%s %.2f" % (k, x / v[1]) for k, x in zip(f, v[2:]))))
P
