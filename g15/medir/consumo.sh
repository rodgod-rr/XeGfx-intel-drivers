#!/bin/bash
# bash g15/medir/consumo.sh: potencia do processador (RAPL) e CPU do WindowServer, uso leve e animacao a 120 Hz. Sem sudo.
# Serve nos dois boots. Deixe os mesmos apps e abas abertos em cada medida. Grava em xegfx-build/testes/.
A=$(cd "$(dirname "$0")" && pwd); X=$(cd "$A/../../../xegfx-build" && pwd); B=$X/testes/bin; mkdir -p "$B"; O=$(mktemp)
[ -x "$B/pkgc" ] || clang -O1 -o "$B/pkgc" "$A/../../../../tools/macos-pkgc.c" -framework CoreFoundation -lIOReport || exit 1
[ "$B/fps" -nt "$A/fps.swift" ] || xcrun swiftc -O -o "$B/fps" "$A/fps.swift" || exit 1
BOOT=diario; sysctl -n kern.bootargs | grep -qE -- "-(g15xegfx|xegfxteste)" && BOOT=XeGfx
WS=$(pgrep -x WindowServer); cpu() { ps -o time= -p $WS | awk '{split($1,t,":"); print t[1]*60+t[2]}'; }
m() { local a q; a=$(cpu); q=$(sysctl -n debug.nvaccel_iop_ok 2>/dev/null || echo 0); "$B/pkgc" 10 > "$O" 2>/dev/null
  awk -v n="$1" '/PKG_ENERGY_STATUS/{p=$NF} /PP0_ENERGY/{c=$NF} /PP1_ENERGY/{g=$NF} END{k=163840; printf "%-18s pacote %5.1f W | nucleos %5.1f W | UHD %4.1f W", n, p/k, c/k, g/k}' "$O"
  echo " | WindowServer $(echo "($(cpu)-$a)*10" | bc)% | $(( ($(sysctl -n debug.nvaccel_iop_ok 2>/dev/null || echo 0)-q)/10 )) quadros XeGfx/s"; }
{ echo "== $(date '+%d/%m %T') | $BOOT | $(uptime | sed 's/^ *//')"
  ps -axo pcpu,comm -r | sed -n 2,7p | sed 's#/.*/##' | tr '\n' ';'; echo
  m "uso leve 1"; m "uso leve 2"; m "uso leve 3"
  "$B/fps" cheia > "$O.f" & sleep 2; m "120 Hz cheia"; wait $!; cat "$O.f"; "$B/fps" > "$O.f" & sleep 2; m "120 Hz janela"; wait $!; cat "$O.f"
  for s in vbl_wait_us vbl_spin_us vbl_hit vbl_miss vbl_late copy_us; do sysctl debug.nvaccel_iop_$s 2>/dev/null; done; } | tee "$X/testes/consumo-$(date +%Y%m%d-%H%M%S).txt"
