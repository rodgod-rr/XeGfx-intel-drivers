#!/bin/bash
# O reforco do relogio (debug.xeaccel_boost) com video tocando: dispara sem precisar? quanto gasta? Desligado, ligado, ligado, desligado,
# 12 s cada, ~1 min. Deixe o video tocando em tela cheia e nao mexa no Mac. No fim tudo volta ao que era.
#   sudo bash g15/medir/ab-reforco-video.sh [segundos por fase]
R=$(cd "$(dirname "$0")/../.." && pwd); [ "$(id -u)" = 0 ] && [ -n "$SUDO_USER" ] || { echo "rode com sudo"; exit 1; }
K=$R/../xegfx-build/testes/bin/pkgc; [ -x "$K" ] || { echo "falta $K"; exit 1; }; S=${1:-12}
v() { sysctl -n "debug.$1" 2>/dev/null; }; A=$(v xeaccel_boost); [ -n "$A" ] || { echo "sem debug.xeaccel_boost"; exit 1; }
volta() { sysctl -w debug.xeaccel_boost="$A" >/dev/null; sleep 1; echo "reforco de volta em $(v xeaccel_boost), piso agora $(v xeaccel_boost_now) MHz, $(v xegfx_freq | grep -oE 'min [0-9]+')"; }
trap volta EXIT; trap 'exit 1' INT TERM
O=$R/out/ab-reforco-video-$(date +%H%M%S).txt; T=$(mktemp -t reforco)
{ pmset -g batt | head -1; echo "comeca em 3 s"; sleep 3
  for c in 0 1 1 0; do sysctl -w debug.xeaccel_boost="$c" >/dev/null || exit 1; sleep 1
    l0=$(v xeaccel_boost_late); b0=$(v xeaccel_boosts); q0=$(v xeaccel_iop_ok); "$K" "$S" > "$T" & p=$!; s=0; n=0; h=0
    while kill -0 $p 2>/dev/null; do f=$(v xegfx_freq | awk '{print $2}'); s=$((s+f)); n=$((n+1)); [ "$(v xeaccel_boost_now)" != 0 ] && h=$((h+1)); sleep 0.2; done
    awk -v c=$c -v t="$S" -v f=$((s/(n?n:1))) -v h=$((100*h/(n?n:1))) -v b=$(($(v xeaccel_boosts)-b0)) -v l=$(($(v xeaccel_boost_late)-l0)) -v q=$(($(v xeaccel_iop_ok)-q0)) \
      '/PKG_ENERGY_STATUS/{p=$NF} /PP0_ENERGY/{i=$NF} /PP1_ENERGY/{g=$NF} END{k=16384*t; printf "reforco %d: pacote %5.1f W | nucleos %5.1f | UHD %4.1f | relogio %4d MHz | com reforco %3d%% do tempo, subiu %d vezes, %d atrasados | %.0f quadros/s\n", c, p/k, i/k, g/k, f, h, b, l, q/t}' "$T"
  done; echo "perdidos $(v xeaccel_iop_xe_async_lost)"; } | tee "$O"
chown "$SUDO_USER" "$O"; echo "gravado em $O"
