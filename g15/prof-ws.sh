#!/bin/bash
# Perfil de CPU do plugin Metal (xe-live bit 4194304): liga por N segundos e mostra, para o WindowServer, quanto da CPU
# de usuario e de sistema dele se passa dentro do nosso driver, por tipo de chamada (draw, bind, pass, commit, worker...).
# O plugin escreve uma linha "prof" a cada 5 s em /tmp/nvmtl.log. Sem sample/spindump. No fim o xe-live volta ao que era.
#   sudo bash g15/prof-ws.sh [segundos, padrao 30]
# Deixe a cena que quer medir na tela (video, maximizar/voltar uma janela varias vezes, rolagem).
set -euo pipefail
N=${1:-30}; F=/Library/GPUBundles/nvmtl-xe/xe-live; BIT=4194304; L=/tmp/nvmtl.log
[ "$(id -u)" = 0 ] || { echo "rode com sudo"; exit 1; }
ANT=$(cat "$F" 2>/dev/null || true)
volta() { if [ -n "$ANT" ]; then echo "$ANT" > "$F"; else rm -f "$F"; fi; }
trap volta EXIT
WS=$(pgrep -x WindowServer | head -1)
ANTES=$(wc -l < "$L" 2>/dev/null || echo 0)
p=$(sysctl -n debug.xeaccel_pipe_perform)
read -r A1 A2 <<< "${ANT:-1979736064}"; echo "$(( A1 | BIT ))${A2:+ $A2}" > "$F"   # o arquivo pode ter dois numeros
echo "perfil ligado por $N s (WindowServer pid $WS)..."
sleep "$N"
q=$(sysctl -n debug.xeaccel_pipe_perform)
volta; trap - EXIT
echo "quadros/s $(( (q-p)/N ))"
{ tail -n +"$((ANTES+1))" "$L" 2>/dev/null | grep "^pid $WS NVMTL: prof" || true; /usr/bin/log show --last "$((N+5))s" --style compact --predicate "processID == $WS AND eventMessage BEGINSWITH \"NVMTL: prof\"" 2>/dev/null | grep "NVMTL: prof" || true; } | sed 's/^.*NVMTL: //' | tail -6
echo "--- outros processos (ultima linha de cada):"
tail -n +"$((ANTES+1))" "$L" | grep "NVMTL: prof" | grep -v "^pid $WS " | awk '{p=$2; l[p]=$0} END{for(p in l) print l[p]}' | cut -c1-240
