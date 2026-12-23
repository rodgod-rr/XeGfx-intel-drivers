#!/bin/bash
# A animacao das janelas melhora com a GPU mais rapida? Minimo do relogio como hoje (300), 1000 e 1450 MHz, ida e volta, com a janela
# de teste do zoom-passos. A janela abre, amplia e reduz sozinha; nao mexa no Mac. ~1 min. No fim o minimo volta ao que era.
#   sudo bash g15/medir/ab-relogio.sh
R=$(cd "$(dirname "$0")/../.." && pwd); [ "$(id -u)" = 0 ] && [ -n "$SUDO_USER" ] || { echo "rode com sudo"; exit 1; }
[ -x "$R/out/zoom-passos" ] || { echo "falta out/zoom-passos (compilar: swiftc -O g15/medir/zoom-passos.swift -o out/zoom-passos)"; exit 1; }
K=debug.xegfx_freq_min   # so aceita MHz de verdade: o atual vem do "min" de debug.xegfx_freq
le() { sysctl -n debug.xegfx_freq | grep -oE "min [0-9]+" | cut -d" " -f2; }; ANT=$(le); [ -n "$ANT" ] || { echo "sem debug.xegfx_freq"; exit 1; }
volta() { sysctl -w $K="$ANT" >/dev/null; echo "minimo de volta em $(le) MHz"; }
trap volta EXIT; trap 'exit 1' INT TERM
O=$R/out/ab-relogio-$(date +%H%M%S).txt; pmset -g batt | head -1
{ for m in "$ANT" 1000 1450 1450 1000 "$ANT"; do sysctl -w $K=$m >/dev/null || exit 1; sleep 0.5; echo "== minimo $m MHz"
    sudo -u "$SUDO_USER" env CENA=texto "$R/out/zoom-passos" 1 2>/dev/null | grep -E '^texto|por passo' & 
    p=$!; s=0; n=0; while kill -0 $p 2>/dev/null; do f=$(sysctl -n debug.xegfx_freq | awk '{print $2}'); s=$((s+f)); n=$((n+1)); sleep 0.2; done; wait $p; echo "   relogio medio $((s/(n?n:1))) MHz"; done; } | tee "$O"
chown "$SUDO_USER" "$O"; echo "perdidos $(sysctl -n debug.xeaccel_iop_xe_async_lost) | gravado em $O"
