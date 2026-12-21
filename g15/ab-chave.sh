#!/bin/bash
# Compara uma chave (sysctl) desligada x ligada no mesmo boot, alternando, enquanto voce maximiza/volta janelas sem parar.
# Mostra, por trecho: quadros/s entregues, espera media de cada 0,1 s pela troca, clock medio da GPU e CPU do WindowServer.
#   sudo bash g15/ab-chave.sh [chave, padrao debug.xeaccel_boost] [segundos por trecho, padrao 10]     (4 trechos: 0 1 1 0)
set -euo pipefail
C=${1:-debug.xeaccel_boost}; N=${2:-10}
[ "$(id -u)" = 0 ] || { echo "rode com sudo"; exit 1; }
ANT=$(sysctl -n "$C") || { echo "a chave $C nao existe neste boot"; exit 1; }
trap 'sysctl -w "$C=$ANT" >/dev/null' EXIT
WS=$(pgrep -x WindowServer | head -1); cpu() { ps -o cputime= -p "$WS" | awk -F: '{s=0; for(i=1;i<=NF;i++) s=s*60+$i; print s}'; }
read -r -p "Enter e maximize/volte a janela sem parar por $((4*N+4)) s... " _
printf '%-6s %8s %10s %9s %8s\n' chave "quadros/s" "troca us" "clock MHz" "WS CPU%"
for v in 0 1 1 0; do
  sysctl -w "$C=$v" >/dev/null; sleep 1
  q0=$(sysctl -n debug.xeaccel_pipe_perform); c0=$(cpu); S=$(mktemp); fim=$(( $(date +%s) + N ))
  while [ "$(date +%s)" -lt "$fim" ]; do echo "$(sysctl -n debug.xeaccel_iop_xe_async_us) $(sysctl -n debug.xegfx_freq | awk '{print $2}')" >> "$S"; sleep 0.1; done
  q1=$(sysctl -n debug.xeaccel_pipe_perform); c1=$(cpu)
  awk -v v="$v" -v q=$((q1-q0)) -v n="$N" -v c="$(echo "$c1 $c0" | awk '{print $1-$2}')" '{a+=$1; f+=$2; k++} END{printf "%-6s %8.1f %10.0f %9.0f %8.0f\n", v, q/n, a/k, f/k, 100*c/n}' "$S"; rm -f "$S"
done
