#!/bin/bash
# O reforco automatico do relogio (debug.xeaccel_boost) na animacao das janelas: desligado, atraso de 4 ms (o padrao dele) e de 2,5 ms,
# ida e volta. Uma janela de teste abre e muda de tamanho sozinha; nao mexa no Mac. ~1 min. No fim tudo volta ao que era.
#   sudo bash g15/medir/ab-reforco.sh
R=$(cd "$(dirname "$0")/../.." && pwd); [ "$(id -u)" = 0 ] && [ -n "$SUDO_USER" ] || { echo "rode com sudo"; exit 1; }
[ -x "$R/out/zoom-passos" ] || { echo "falta out/zoom-passos (compilar: swiftc -O g15/medir/zoom-passos.swift -o out/zoom-passos)"; exit 1; }
v() { sysctl -n "debug.$1"; }; A=$(v xeaccel_boost) && U=$(v xeaccel_boost_us) || exit 1
volta() { sysctl -w debug.xeaccel_boost="$A" debug.xeaccel_boost_us="$U" >/dev/null; sleep 1; echo "reforco de volta em $(v xeaccel_boost), piso agora $(v xeaccel_boost_now) MHz, minimo $(v xegfx_freq | grep -oE 'min [0-9]+')"; }
trap volta EXIT; trap 'exit 1' INT TERM
O=$R/out/ab-reforco-$(date +%H%M%S).txt; pmset -g batt | head -1
{ for c in "0 4000" "1 4000" "1 2500" "1 2500" "1 4000" "0 4000"; do set -- $c; sysctl -w debug.xeaccel_boost_us="$2" debug.xeaccel_boost="$1" >/dev/null || exit 1; sleep 0.6
    b0=$(v xeaccel_boosts); l0=$(v xeaccel_boost_late); echo "== reforco $1, atraso a partir de $2 us"
    sudo -u "$SUDO_USER" env CENA=texto "$R/out/zoom-passos" 1 2>/dev/null | grep -E '^texto|por passo' &
    p=$!; s=0; n=0; h=0; while kill -0 $p 2>/dev/null; do f=$(v xegfx_freq | awk '{print $2}'); s=$((s+f)); n=$((n+1)); [ "$(v xeaccel_boost_now)" != 0 ] && h=$((h+1)); sleep 0.1; done; wait $p
    echo "   relogio medio $((s/(n?n:1))) MHz | com reforco $((100*h/(n?n:1)))% do tempo | subiu $(($(v xeaccel_boosts)-b0)) vezes, $(($(v xeaccel_boost_late)-l0)) quadros atrasados"; done; } | tee "$O"
chown "$SUDO_USER" "$O"; echo "perdidos $(v xeaccel_iop_xe_async_lost) | gravado em $O"
