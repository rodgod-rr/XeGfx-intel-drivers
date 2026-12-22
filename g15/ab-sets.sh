#!/bin/bash
# A/B da reciclagem de conjuntos de descritores do plugin (xe-live bit 16777216), com o perfil (bit 4194304) ligado nos
# dois estados. Mesma cena na tela durante todo o teste. Mostra quadros/s, CPU do WindowServer (top) e a linha "prof"
# dele (CPU dentro do driver, partes do draw, conjuntos/s). No fim o xe-live volta ao que era.
#   sudo bash g15/ab-sets.sh [segundos por medida, padrao 20] [rodadas, padrao 2]
set -euo pipefail
N=${1:-20}; R=${2:-2}; F=/Library/GPUBundles/nvmtl-xe/xe-live; BIT=16777216; PROF=4194304; L=/tmp/nvmtl.log
[ "$(id -u)" = 0 ] || { echo "rode com sudo"; exit 1; }
ANT=$(cat "$F" 2>/dev/null || true); BASE=$(( (${ANT:-1979736064} & ~BIT) | PROF ))
volta() { if [ -n "$ANT" ]; then echo "$ANT" > "$F"; else rm -f "$F"; fi; }
trap volta EXIT
WS=$(pgrep -x WindowServer | head -1)
mede() {
  local p q t n0
  n0=$(wc -l < "$L"); p=$(sysctl -n debug.xeaccel_pipe_perform)
  t=$(top -l 2 -s "$N" -n 500 -stats pid,cpu,command | awk '/^PID/{k++; next} k==2 && NF>=3' | awk -v ws="$WS" '$1==ws{print $2}')
  q=$(sysctl -n debug.xeaccel_pipe_perform)
  printf "%-10s quadros/s %4d | WindowServer %5.1f%%\n" "$1" $(( (q-p)/N )) "${t:-0}"
  tail -n +"$((n0+1))" "$L" | grep "^pid $WS NVMTL: prof" | tail -1 | sed 's/^pid [0-9]* NVMTL: prof [0-9.]* s:/   /'
}
echo "mesma cena na tela durante todo o teste; $R rodadas de $N s por estado"
for r in $(seq "$R"); do
  echo "$BASE" > "$F"; sleep 6; mede desligado
  echo $(( BASE | BIT )) > "$F"; sleep 6; mede ligado
done
