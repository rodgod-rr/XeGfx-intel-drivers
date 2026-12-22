#!/bin/bash
# As quatro combinacoes (lista por uso x blocos) numa bancada, com o plugin e o Mesa em teste. Sem sudo, ~20 s.
#   bash g15/medir/lista-uso.sh [programa=lista-uso] [args...]
R=$(cd "$(dirname "$0")/../.." && pwd); . "$R/g15/compilar/env.sh"; T=$XB/out-dev/teste; B=${1:-lista-uso}; shift
export NVMTL_PROCESS_ENV=1 NVMTL_ICD_LIB=$T/lib/libvulkan_intel.dylib PLUGIN=$T/NVMTLDriverXe.bundle/Contents/MacOS/NVMTLDriverXe
for m in ${MODOS:-"0 0" "1 0" "0 1" "1 1"}; do set -- "$@"; IFS=' ,' read -r l b <<< "$m"
  NVMTL_USE_LIST=$l NVMTL_SHARE_MEM=$b "$R/out/$B" "$@" </dev/null 2>/dev/null > /tmp/lu.$$ & p=$!; wait $p; s=$?
  echo "lista $l blocos $b (saida $s): $(tail -${LINHAS:-1} /tmp/lu.$$)"
  /usr/bin/log show --last 1m --style compact --predicate "processID == $p AND eventMessage CONTAINS 'use list'" 2>/dev/null | grep -o 'use list.*' | tail -1; done; rm -f /tmp/lu.$$
sysctl debug.xeaccel_iop_xe_async_lost
