#!/bin/bash
# A tela em blocos ("X", xe-live, segundo numero, bit 8), sem reiniciar: o WindowServer rele o xe-live a cada 250 ms. No fim o xe-live volta ao que era
# e a tela volta para linhas sozinha.
#   sudo bash g15/ab-tela-blocos.sh           primeiro teste: 8 segundos em blocos, com uma janela em movimento
#   sudo bash g15/ab-tela-blocos.sh medir     compara a tela cheia ligada e desligada, ~2 minutos; nao mexa no Mac
#   sudo BIT=6144 bash g15/ab-tela-blocos.sh medir   o mesmo com outra chave do segundo numero que o WindowServer releia (6144: as copias rapidas)
set -euo pipefail
[ "$(id -u)" = 0 ] || { echo "rode com sudo"; exit 1; }
R=$(cd "$(dirname "$0")/.." && pwd); MODO=${1:-}; V=${2:-}; BIT=${BIT:-8}; F=/Library/GPUBundles/nvmtl-xe/xe-live; U=${SUDO_USER:?}; T=$(mktemp -d /tmp/ab-tela.XXXXXX)
grep -aq NVMTL_SCREEN_X /Library/GPUBundles/NVMTLDriverXe.bundle/Contents/MacOS/NVMTLDriverXe || { echo "o plugin instalado nao tem a novidade: instale o pacote e reinicie"; exit 1; }
[ -f "$F" ] || { echo "falta o arquivo $F"; exit 1; }
ANTES=$(cat "$F"); read -r N1 N2 <<<"$ANTES" || true; N2=${N2:-0}; INI=$(date '+%Y-%m-%d %H:%M:%S')
FMIN=$(sysctl -n debug.xegfx_freq | sed -E 's/.* min ([0-9]+).*/\1/')   # o clock fica no maximo durante a medida: so assim os ms de GPU se comparam
poe() { echo "$1" > "$F.novo"; chmod 644 "$F.novo"; mv -f "$F.novo" "$F"; }   # inteiro de uma vez
fim() { poe "$ANTES"; sysctl -q debug.xegfx_freq_min="$FMIN" >/dev/null 2>&1 || true; rm -rf "$T"; }; trap fim EXIT
conta() { sysctl debug.xeaccel_iop_xe_tile_ok debug.xeaccel_iop_xe_tile_copied debug.xeaccel_iop_xe_flip_ok debug.xeaccel_iop_xe_flip_fallback debug.xeaccel_iop_xe_async_lost 2>/dev/null | sed 's/debug.xeaccel_iop_//' | tr '\n' ' '; echo; }
diz() { /usr/bin/log show --start "$INI" --info --style compact --predicate 'process == "WindowServer" AND eventMessage CONTAINS "tile: "' 2>/dev/null | grep -oE '[0-9:]{8}\.[0-9]+|tile: .*' | paste - - | tail -20 || true; }
swiftc -O "$R/g15/medir/tela-cheia.swift" -o "$T/tela-cheia" 2>/dev/null; chmod -R a+rX "$T"
if [ "$MODO" != medir ]; then
  O=$R/out/tela-blocos-uso-$(date +%H%M%S).txt
  { conta; echo "ligando por 8 segundos: a tela tem de continuar normal (sem listras nem quadrados trocados)"; poe "$N1 $((N2 | 8))"; sleep 2
    launchctl asuser "$(id -u "$U")" sudo -u "$U" "$T/tela-cheia" nativa 2 | cut -c1-150; sleep 1; poe "$ANTES"; echo "desligado"; sleep 3; conta; echo "o que o WindowServer diz:"; diz; } | tee "$O"
  chown "$U" "$O"; echo "resultado: $O"; exit 0
fi
sysctl debug.xegfx_freq_min="$(sysctl -n debug.xegfx_freq | sed -E 's/.* RP0 ([0-9]+).*/\1/')" >/dev/null
for m in "desligado 0" "ligado $BIT" "ligado $BIT" "desligado 0" "desligado 0" "ligado $BIT"; do set -- $m
  poe "$N1 $(( (N2 & ~BIT) | $2 ))"; sleep 1.3   # o arquivo tem hora em segundos inteiros
  launchctl asuser "$(id -u "$U")" sudo -u "$U" "$T/tela-cheia" nativa 3 $V | sed -E "s/ \| (WS|[0-9]+ envios).*//; s/^/$(printf %-10s "$1") /"
done | tee "$T/tudo"
echo; python3 -I - "$T/tudo" <<'P' | tee "$R/out/ab-tela-bit$BIT-$(date +%H%M%S).txt"
import re, sys, collections as C
D = C.defaultdict(list)
for l in open(sys.argv[1]):
    m = re.match(r"(\S+)\s+(entrar|sair)\s*\|\s*(\d+) q/s .*?maior (\d+) ms.*?tela mediana (\d+).*?desenho (\d+) ms", l)
    if m: D[m[1], m[2]].append((int(m[3]), int(m[4]), int(m[5]), int(m[6])))
med = lambda v: sorted(v)[len(v) // 2]
print("mediana          | q/s | maior buraco | entrega->tela | GPU desenhando por transicao")
for f in ("entrar", "sair"):
    for k in ("desligado", "ligado"):
        v = D[k, f]
        if v: print("%-6s %-10s| %3d | %4d ms      | %3d ms        | %4d ms   (%d voltas: %s)" % (f, k, *[med(x) for x in zip(*v)], len(v), " ".join(str(x[3]) for x in v)))
P
chown "$U" "$R"/out/ab-tela-blocos-*.txt
poe "$ANTES"; sleep 2; echo; conta; echo "o que o WindowServer diz:"; diz
