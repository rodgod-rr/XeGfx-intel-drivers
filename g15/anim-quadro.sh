#!/bin/bash
# Onde vai o tempo do quadro durante maximizar/voltar janelas. Durante N s (maximize e volte o Safari/Claude o tempo
# todo): quadros/s, CPU do WindowServer (top), perfil do plugin dentro dele (xe-live bit 4194304) e, amostrando a cada
# 0,1 s, a ultima troca do trabalhador (pronto da GPU + vblank ate a imagem estar no painel) e a espera pelo vblank.
# O WindowServer so entrega o proximo quadro quando a troca anterior termina, entao q/s ~ 1 / (render + troca).
#   sudo bash g15/anim-quadro.sh [segundos, padrao 20]
set -euo pipefail
N=${1:-20}; F=/Library/GPUBundles/nvmtl-xe/xe-live; BIT=4194304; L=/tmp/nvmtl.log
[ "$(id -u)" = 0 ] || { echo "rode com sudo"; exit 1; }
ANT=$(cat "$F" 2>/dev/null || true)
volta() { if [ -n "$ANT" ]; then echo "$ANT" > "$F"; else rm -f "$F"; fi; }
trap volta EXIT
WS=$(pgrep -x WindowServer | head -1)
ANTES=$(wc -l < "$L" 2>/dev/null || echo 0)
read -r A1 A2 <<< "${ANT:-1979736064}"; echo "$(( A1 | BIT ))${A2:+ $A2}" > "$F"   # o arquivo pode ter dois numeros
read -r -p "Enter e maximize/volte durante $N s... " _
p=$(sysctl -n debug.xeaccel_pipe_perform); w0=$(sysctl -n debug.xeaccel_surface_gpu_waits)
S=$(mktemp)
( end=$(( $(date +%s) + N )); while [ "$(date +%s)" -lt "$end" ]; do
    echo "$(sysctl -n debug.xeaccel_iop_xe_async_us) $(sysctl -n debug.xeaccel_iop_vbl_wait_us) $(sysctl -n debug.xegfx_freq | awk '{print $2}')"; sleep 0.1; done ) > "$S" &
t=$(top -l 2 -s "$N" -n 500 -stats pid,cpu,command | awk '/^PID/{k++; next} k==2 && NF>=3' | awk -v ws="$WS" '$1==ws{print $2}')
wait
q=$(sysctl -n debug.xeaccel_pipe_perform); w1=$(sysctl -n debug.xeaccel_surface_gpu_waits)
volta; trap - EXIT
fps=$(( (q-p)/N ))
printf "quadros/s %d (%.1f ms por quadro) | WindowServer %s%% CPU (%.1f ms de CPU por quadro)\n" "$fps" \
  "$(echo "1000/($fps+0.001)" | bc -l)" "${t:-?}" "$(echo "${t:-0}*10/($fps+0.001)" | bc -l)"
echo "esperas pela GPU antes da troca: $(( w1-w0 )) em $(( q-p )) quadros"
sort -n -k1 "$S" | awk '{a[NR]=$1; v+=$2; f+=$3; if ($3>fm) fm=$3} END{ if (NR) printf "troca (GPU pronta + vblank + painel): mediana %.1f ms, p90 %.1f ms | espera do vblank media %.1f ms | GPU media %d MHz, max %d (%d amostras)\n", a[int(NR/2)+1]/1000, a[int(NR*0.9)+1]/1000, v/NR/1000, f/NR, fm, NR }'
rm -f "$S"
echo "--- perfil do plugin no WindowServer (linhas de 5 s):"
{ tail -n +"$((ANTES+1))" "$L" 2>/dev/null | grep "^pid $WS NVMTL: prof" || true; /usr/bin/log show --last "$((N+5))s" --style compact --predicate "processID == $WS AND eventMessage BEGINSWITH \"NVMTL: prof\"" 2>/dev/null | grep "NVMTL: prof" || true; } | sed 's/^.*NVMTL: //' | cut -c1-400 | tail -6
echo "--- GPU dos outros processos (ultima linha 'prof gpu' de cada log do plugin alterado no ultimo minuto):"
for f in $(find /tmp /private/var/folders /Users/*/Library/Containers -name nvmtl.log -mmin -1 2>/dev/null); do
  grep "NVMTL: prof gpu" "$f" | grep -v "^pid $WS " | awk '{l[$2]=$0} END{for (p in l) print l[p]}' | while read -r ln; do
    pid=$(echo "$ln" | awk '{print $2}'); echo "$(ps -o comm= -p "$pid" 2>/dev/null | xargs basename 2>/dev/null || echo "?") $ln" | cut -c1-260; done
done
