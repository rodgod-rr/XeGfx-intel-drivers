#!/bin/bash
# Compara a tela cheia com e sem os tres desvios do plugin, na mesma tela, sem reiniciar (o WindowServer rele o xe-live a cada 250 ms):
#   33554432 alvo linear pintado numa imagem comum; 67108864 passada que le o proprio alvo sem copiar a tela inteira;
#   134217728 limpar so o pedaco usado de uma textura grande (os_tres = 234881024; os_dois = sem este).
#   sudo bash g15/ab-tela-cheia.sh [vazia]      ~2 minutos; nao mexa no Mac. No fim o xe-live volta ao que era.
set -euo pipefail
[ "$(id -u)" = 0 ] || { echo "rode com sudo"; exit 1; }
R=$(cd "$(dirname "$0")/.." && pwd); V=${1:-}; F=/Library/GPUBundles/nvmtl-xe/xe-live; U=${SUDO_USER:?}; T=$(mktemp -d /tmp/ab-tela.XXXXXX)
grep -aq NVMTL_PART_CLEAR /Library/GPUBundles/NVMTLDriverXe.bundle/Contents/MacOS/NVMTLDriverXe || { echo "o plugin instalado nao tem os desvios"; exit 1; }
ANTES=; [ -f "$F" ] && ANTES=$(cat "$F"); BASE=$(( ${ANTES:-1979736064} & ~(33554432 | 67108864 | 134217728) ))
poe() { echo "$1" > "$F.novo"; chmod 644 "$F.novo"; mv -f "$F.novo" "$F"; }   # inteiro de uma vez
fim() { if [ -n "$ANTES" ]; then poe "$ANTES"; else rm -f "$F"; sleep 0.1; fi; rm -rf "$T"; }; trap fim EXIT
swiftc -O "$R/g15/medir/tela-cheia.swift" -o "$T/tela-cheia" 2>/dev/null; chmod -R a+rX "$T"
for m in "desligado 0" "os_dois 100663296" "os_tres 234881024" "os_tres 234881024" "os_dois 100663296" "desligado 0"; do set -- $m
  poe $((BASE + $2)); sleep 1.3   # o arquivo tem hora em segundos inteiros
  launchctl asuser "$(id -u "$U")" sudo -u "$U" "$T/tela-cheia" nativa 3 $V | sed -E "s/ \| (WS|[0-9]+ envios).*//; s/^/$(printf %-10s "$1") /"
done | tee "$T/tudo"
echo; python3 -I - "$T/tudo" <<'P'
import re, sys, collections as C
D = C.defaultdict(list); fim = C.defaultdict(list)
for l in open(sys.argv[1]):
    m = re.match(r"(\S+)\s+(entrar|sair)\s*\|\s*(\d+) q/s .*?maior (\d+) ms.*?tela mediana (\d+)", l)
    if m: D[m[1], m[2]].append((int(m[3]), int(m[4]), int(m[5])))
med = lambda v: sorted(v)[len(v) // 2]
print("mediana         | q/s | maior buraco | entrega->tela")
for f in ("entrar", "sair"):
    for k in ("desligado", "os_dois", "os_tres"):
        v = D[k, f]
        if v: print("%-6s %-10s | %3d | %4d ms      | %3d ms   (%d voltas: %s q/s)" % (f, k, *[med(x) for x in zip(*v)], len(v), " ".join(str(x[0]) for x in v)))
P
