#!/bin/bash
# Mede se cada envio a GPU deixa memoria presa no kernel (blocos de 128 B, zona kalloc.128). Sem sudo, ~25 s.
#   bash g15/medir/vazamento.sh        3 rodadas de 8000 envios, com pausas para o ruido do sistema
# Antes do conserto (22/12, 0.2.1-2): +8288, +8770 e +8620 blocos por rodada; parado, +270 a +582 em 4 s.
set -u
R=$(cd "$(dirname "$0")/../.." && pwd); B=$R/out/envios; mkdir -p "$R/out"
[ "$B" -nt "$R/g15/medir/envios.m" ] || xcrun clang -fobjc-arc -O1 -framework Metal -framework Foundation "$R/g15/medir/envios.m" -o "$B" || exit 1
k() { zprint 2>/dev/null | awk '$1=="kalloc.128"{s+=$7} END{print s+0}'; }
e() { sysctl -n debug.xegfx_eb | grep -oE 'calls [0-9]+' | cut -d' ' -f2; }
echo "threads antes: $(sysctl -n debug.xegfx_threads)"
for t in parado envios parado envios parado envios; do
  a=$(k); x=$(e); s=$(date +%s)
  if [ $t = envios ]; then "$B" 8000 >/dev/null 2>&1 || { echo "os envios falharam"; exit 1; }; else sleep 4; fi
  echo "$t: blocos de 128 B +$(( $(k) - a )), envios +$(( $(e) - x )), $(( $(date +%s) - s )) s"
done
echo "threads depois: $(sysctl -n debug.xegfx_threads)"; sysctl debug.xeaccel_iop_xe_async_lost
