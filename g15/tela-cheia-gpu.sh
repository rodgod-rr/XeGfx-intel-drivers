#!/bin/bash
# GPU por passada do WindowServer ao entrar e ao sair da tela cheia (janela de teste, sem tocar em nada).
# Usa o "passtime" do plugin (pedido em /tmp) e separa as passadas pela fase que o tela-cheia anota.
#   bash g15/tela-cheia-gpu.sh [voltas, padrao 4] [vazia]      (com sudo so se o log do WindowServer nao puder ser lido)
set -euo pipefail
R=$(cd "$(dirname "$0")/.." && pwd); N=${1:-4}; V=${2:-}; REQ=/tmp/nvmtl-passtime-request; T=$(mktemp -d /tmp/tela-cheia.XXXXXX); export FASE=$T/fase
swiftc -O "$R/g15/medir/tela-cheia.swift" -o "$T/tela-cheia" 2>/dev/null; chmod -R a+rwX "$T"
WS=$(pgrep -x WindowServer | head -1); fim() { rm -f "$REQ"; rm -rf "$T"; }; trap fim EXIT
achar() { ls "/tmp/nvmtl-passtime-$WS.log" 2>/dev/null || find /private/var/folders -name "nvmtl-passtime-$WS.log" 2>/dev/null | head -1; }
# 2000 passadas por pedido, com pixels, so para o WindowServer; mv para o plugin nunca ler o pedido pela metade
pedir() { echo "2000 pixels pid $WS" > "$T/pedido"; chmod 666 "$T/pedido"; mv -f "$T/pedido" "$REQ"; }
echo parado > "$FASE"; pedir; sleep 1.5; LOG=$(achar || true)
[ -n "$LOG" ] && [ -r "$LOG" ] || { echo "log de passadas do WindowServer nao encontrado ou sem leitura: rode com sudo"; exit 1; }
if [ "$(id -u)" = 0 ]; then U=${SUDO_USER:?}; rodar() { launchctl asuser "$(id -u "$U")" sudo -u "$U" env FASE="$FASE" "$@"; }; else rodar() { "$@"; }; fi
rodar "$T/tela-cheia" nativa "$N" $V > "$T/saida" & P=$!
agora() { perl -MTime::HiRes=time -e 'printf "%.3f", time'; }
: > "$T/marcas"   # hora, linhas do log, fase: tambem mostra os trechos cegos (o plugin rearma a cada pedido, ate 250 ms depois)
while kill -0 $P 2>/dev/null; do [ -e "$REQ" ] || pedir
  echo "$(agora) $(wc -l < "$LOG") $(cat "$FASE" 2>/dev/null || echo parado)" >> "$T/marcas"; sleep 0.01; done
rm -f "$REQ"; sleep 0.5
sed -E 's/ \| (WS|[0-9]+ envios).*//' "$T/saida"
B=$R/out/passadas-$(date +%H%M%S).txt   # bruto: fase e linha de cada passada, para olhar de novo sem repetir a medida
python3 -I - "$T/marcas" "$LOG" /tmp/nvmtl.log "$B" <<'P'
import os, re, sys, collections as C
bruto = open(sys.argv[4], "w")
if os.environ.get("SUDO_UID"): os.chown(sys.argv[4], int(os.environ["SUDO_UID"]), int(os.environ["SUDO_GID"]))
M = [(float(a), int(b), c) for a, b, c in (l.split()[:3] for l in open(sys.argv[1])) if c in ("parado", "entrar", "sair")]
nome = {}
for l in open(sys.argv[3], errors="replace"):
    m = re.search(r"pipeline key: fragment (\S+) spv-fnv (\w+) air \w+(?: fc (\S+))?", l)
    if m: nome[m[2]] = m[1].replace("fixed_frag_lph_cph", "fixo") + (":" + m[3] if m[3] else "")
L = open(sys.argv[2]).read().split("\n"); D = C.defaultdict(lambda: C.defaultdict(list)); cob = C.Counter(); tot = C.Counter()
# trecho coberto: o log cresceu ha menos de 60 ms
ult = None
for (t0, n0, f), (t1, n1, _) in zip(M, M[1:]):
    tot[f] += t1 - t0
    if n1 > n0: ult = t1
    if ult and t1 - ult < 0.06: cob[f] += t1 - t0
    for l in L[n0:n1]:
        w = l.split()
        if l: bruto.write(f + " " + l + "\n")
        if len(w) >= 15 and w[2] == "pass": D[f][w[1]].append((w[4], float(w[8]), float(w[10]), [x for x in w[12:16] if x != "00000000"],
            [int(w[i]) for i in (17, 19, 21, 23)] if len(w) >= 26 else None))   # desenhos, carrega, linear, pixels
for f in ("parado", "entrar", "sair"):
    if not D[f]: continue
    cb = D[f].values(); n = len(D[f]); ps = [p for c in cb for p in c]; g = sum(p[1] for p in ps) / 1000; v = sum(p[2] for p in ps) / 1000
    print("\n== %s: %d envios, %.1f passadas, %.2f ms em passadas + %.2f entre elas por envio | coberto %.1f de %.1f s: %.0f envios/s, WindowServer ocupa a GPU ~%.0f%%" %
          (f, n, len(ps) / n, g / n, v / n, cob[f], tot[f], n / max(cob[f], .01), (g + v) / 10 / max(cob[f], .01)))
    # tudo somado por tipo de alvo, e quanto das passadas lineares vem em sequencia no mesmo tamanho (dariam um alvo comum so)
    s = C.defaultdict(lambda: [0, 0, 0.0]); seq = [0, 0, 0.0]
    for c in cb:
        ant = None
        for p in c:
            if not p[4]: continue
            m = s["linear" if p[4][2] else "comum ", "carrega" if p[4][1] else "limpa  "]; m[0] += 1; m[1] += p[4][0]; m[2] += p[1] / 1000
            if p[4][2] and p[4][1] and ant == p[0]: seq[0] += 1; seq[2] += p[1] / 1000
            ant = p[0] if p[4][2] else None
    for (a, b), m in sorted(s.items(), key=lambda x: -x[1][2]):
        print("  soma %s %s: %5.1f%% do tempo, %5.2f ms e %5.2f passadas por envio, %.1f desenhos cada" % (a, b, 100 * m[2] / g, m[2] / n, m[0] / n, m[1] / m[0]))
    print("  lineares em sequencia no mesmo tamanho: %.1f%% do tempo, %.2f por envio" % (100 * seq[2] / g, seq[0] / n))
    k = C.defaultdict(list)
    for p in ps: k[p[0], tuple(p[3]), tuple(p[4][1:3]) if p[4] else None].append((p[1] / 1000, p[4]))
    for (tam, fs, tipo), v in sorted(k.items(), key=lambda x: -sum(y[0] for y in x[1]))[:12]:
        t = sorted(y[0] for y in v); a, b = map(int, tam.split("x")); ex = ""
        if tipo is not None:   # menor x mediana x media: a mesma passada variar muito indica espera, nao desenho
            px = [y[1][3] for y in v if y[1][3] >= 0]
            ex = " menor %5.2f mediana %5.2f | %4.1f desenhos, %.2fx a area, %s, %s |" % (t[0], t[len(t) // 2], sum(y[1][0] for y in v) / len(v),
                 sum(px) / max(len(px), 1) / (a * b), "carrega" if tipo[0] else "limpa  ", "linear" if tipo[1] else "comum ")
        print("%5.1f%% | %5.2f ms cada | %5.2f por envio | %-9s |%s %s" % (100 * sum(t) / g, sum(t) / len(t), len(t) / n, tam, ex, " + ".join(nome.get(x, x) for x in fs) or "(limpeza)"))
P
echo; echo "=== passadas que refazem uma imagem ja feita (precisa do plugin de diagnostico, com nvmtl_dup.h)"; python3 -I "$R/g15/medir/repetidas.py" "$B" || true
