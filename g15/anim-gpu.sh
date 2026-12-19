#!/bin/bash
# Tempo de GPU por passe de desenho do WindowServer durante maximizar/voltar (sem compilar: o plugin ja tem o
# "passtime", timestamps de GPU no inicio e no fim de cada render pass, ligado pelo arquivo de pedido em /tmp).
# Mostra o total de GPU em passes por quadro e os passes que mais custam, por tamanho e formato.
#   sudo bash g15/anim-gpu.sh [segundos, padrao 20]
set -euo pipefail
N=${1:-20}; REQ=/tmp/nvmtl-passtime-request
[ "$(id -u)" = 0 ] || { echo "rode com sudo"; exit 1; }
WS=$(pgrep -x WindowServer | head -1)
achar() { ls /tmp/nvmtl-passtime-"$WS".log 2>/dev/null || find /private/var/folders -name "nvmtl-passtime-$WS.log" 2>/dev/null | head -1; }
LOG=$(achar || true); L0=0; [ -n "$LOG" ] && L0=$(wc -l < "$LOG")
trap 'rm -f "$REQ"' EXIT
read -r -p "Enter e maximize/volte durante $N s... " _
p=$(sysctl -n debug.xeaccel_pipe_perform)
touch "$REQ"; chmod 666 "$REQ"
end=$(( $(date +%s) + N ))
while [ "$(date +%s)" -lt "$end" ]; do [ -e "$REQ" ] || touch "$REQ"; sleep 0.2; done   # rearma (400 passes por pedido)
rm -f "$REQ"; sleep 1
q=$(sysctl -n debug.xeaccel_pipe_perform); F=$(( q-p ))
LOG=$(achar || true)
[ -n "$LOG" ] || { echo "sem log de passtime do WindowServer (pid $WS)"; exit 1; }
tail -n +"$((L0+1))" "$LOG" > /tmp/anim-gpu.$$
echo "quadros $F em $N s ($(( F/N )) q/s) | log $LOG"
awk -v F="$F" '$3=="pass" { k=$5" fmt "$7; n[k]++; g[k]+=$9; tot+=$9; np++; if ($9>mx) mx=$9; cb[$2]=1; if ($4>0) gap+=$11 }
  END { nc=0; for (c in cb) nc++;
    printf "passes medidos %d em %d command buffers | GPU em passes %.1f ms no total, %.2f ms por passe, maior %.1f ms\n", np, nc, tot/1000, (np?tot/np/1000:0), mx/1000;
    if (nc) printf "por command buffer: %.1f passes, %.2f ms de GPU em passes, %.2f ms entre passes\n", np/nc, tot/nc/1000, gap/nc/1000;
    print "passes que mais custam (tamanho fmt: vezes, ms total, ms medio):";
    for (k in n) printf "%10.1f %s %d %.2f\n", g[k]/1000, k, n[k], g[k]/n[k]/1000 | "sort -rn | head -12" }' /tmp/anim-gpu.$$
echo "(medido so durante os pedidos: o total por quadro vale para os command buffers com passes medidos)"
rm -f /tmp/anim-gpu.$$
