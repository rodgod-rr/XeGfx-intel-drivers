#!/bin/bash
# A/B do "host keep" do plugin (xe-live bit 2097152): alterna desligado/ligado e mede, com a MESMA cena na tela
# (ex.: um video tocando no Safari), quadros/s, CPU do WindowServer, kernel_task, de todos os processos somados
# e quantos objetos novos o kernel liga por segundo (debug.xegfx_eb binds).
#   sudo bash g15/ab-hostkeep.sh [segundos por medida, padrao 20] [rodadas, padrao 2]
# O bit e lido pelo plugin a cada 250 ms, sem reiniciar nada. No fim o xe-live volta ao que era.
set -euo pipefail
N=${1:-20}; R=${2:-2}; F=/Library/GPUBundles/nvmtl-xe/xe-live; BIT=2097152
[ "$(id -u)" = 0 ] || { echo "rode com sudo"; exit 1; }
ANT=$(cat "$F" 2>/dev/null || true); BASE=$(( ${ANT:-1979736064} & ~BIT ))
volta() { if [ -n "$ANT" ]; then echo "$ANT" > "$F"; else rm -f "$F"; fi; }
trap volta EXIT
eb() { sysctl -n debug.xegfx_eb | awk '{print $2, $6}'; }   # calls binds
mede() {   # top: %CPU de cada processo na media dos N s (segunda amostra), kernel_task incluido
  local a b p q t
  a=($(eb)); p=$(sysctl -n debug.xeaccel_pipe_perform)
  t=$(top -l 2 -s "$N" -n 500 -stats pid,cpu,command | awk '/^PID/{k++; next} k==2 && NF>=3')
  b=($(eb)); q=$(sysctl -n debug.xeaccel_pipe_perform)
  echo "$t" | awk -v nome="$1" -v fps=$(( (q-p)/N )) -v ebs=$(( (b[0]-a[0])/N )) -v binds=$(( (b[1]-a[1])/N )) '
    { d=$2; tot+=d; c=$3; for(i=4;i<=NF;i++) c=c" "$i
      if (c=="WindowServer") ws=d; else if (c=="kernel_task") kt=d; else if (c ~ /^com.apple.WebKit/) wk+=d }
    END { printf "%-10s quadros/s %4d | WindowServer %5.1f%% | kernel_task %5.1f%% | WebKit %5.1f%% | TOTAL %6.1f%% | execbuf/s %4d | binds/s %3d\n", nome, fps, ws, kt, wk, tot, ebs, binds }'
}
echo "mesma cena na tela durante todo o teste; $R rodadas de $N s por estado"
for r in $(seq "$R"); do
  echo "$BASE" > "$F"; sleep 3; mede desligado
  echo $(( BASE | BIT )) > "$F"; sleep 3; mede ligado
done
grep -h "host keep" /tmp/nvmtl.log 2>/dev/null | tail -1 || true
