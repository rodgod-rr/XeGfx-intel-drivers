#!/bin/bash
# Lista por uso x blocos no WindowServer, sem reiniciar. Primeiro so confere (a GPU recebe a lista completa); a lista curta
# so e ligada se a conferencia nao achar nada faltando. No fim, ou com Ctrl+C, o xe-live volta ao que era.
#   sudo bash g15/ab-lista.sh          ~2,5 minutos, com um video tocando
set -u; R=$(cd "$(dirname "$0")/.." && pwd); F=/Library/GPUBundles/nvmtl-xe/xe-live; [ "$(id -u)" = 0 ] || { echo "rode com sudo"; exit 1; }
grep -aq xegfx_anv_submit_list /Library/GPUBundles/nvmtl-xe/libvulkan_intel.dylib || { echo "o Mesa instalado nao tem a lista por uso"; exit 1; }
B=536870912; L=1073741824; C=2147483648; WS=$(pgrep -x WindowServer); I=$(date '+%Y-%m-%d %H:%M:%S')
ANTES=; [ -f "$F" ] && ANTES=$(cat "$F"); BASE=$(( ${ANTES:-1979736064} & ~(B | L | C) ))
poe() { echo "$1" > "$F.novo"; chmod 644 "$F.novo"; mv -f "$F.novo" "$F"; sleep 1.3; }   # o arquivo tem hora em segundos inteiros
fim() { if [ -n "$ANTES" ]; then poe "$ANTES"; else rm -f "$F"; fi; echo "xe-live: ${ANTES:-sem arquivo}"; }; trap fim EXIT; trap 'exit 130' INT TERM
diz() { /usr/bin/log show --start "$I" --style compact --predicate "processID == $WS AND eventMessage CONTAINS 'use list'" 2>/dev/null | grep -o 'use list.*'; }
echo "1) conferindo por 40 s: abra e feche janelas, menus, Mission Control e a tela cheia"
poe $((BASE + B + C)); sleep 40; poe $((BASE + B)); sleep 3
diz | sort | uniq -c | sort -rn | grep -v 'mode' | head -6; U=$(diz | grep mode | tail -1); echo "   ${U:-sem registro}"
n=$(sed -nE 's/.* ([0-9]+) lists,.*/\1/p' <<< "$U"); r=$(sed -nE 's/.* ([0-9]+) referenced.*/\1/p' <<< "$U"); b=$(sed -nE 's/.* ([0-9]+) bound.*/\1/p' <<< "$U")
if [ "${n:-0}" -lt 500 ]; then echo "poucas listas conferidas: a lista curta NAO foi ligada"; exit 1; fi
if [ "$r" != 0 ] || [ "$b" != 0 ]; then echo "falta recurso na lista curta: ela NAO foi ligada"; exit 1; fi
echo "2) nada faltando. Medindo: nao mexa no Mac"
cpu() { ps -o time= -p "$WS" | awk -F'[:.]' '{print $1*6000+$2*100+$3}'; }
for m in "nenhuma 0" "lista $L" "blocos $B" "as_duas $((B + L))" "as_duas $((B + L))" "blocos $B" "lista $L" "nenhuma 0"; do set -- $m
  poe $((BASE + $2)); q=$(sysctl -n debug.xeaccel_iop_ok); a=$(cpu); e=$(bash "$R/g15/medir/envio.sh" 9); z=$(cpu); p=$(sysctl -n debug.xeaccel_iop_ok)
  printf '%-8s %s | WindowServer %d%% | %d composicoes/s\n' "$1" "$e" $(( (z - a) / 9 )) $(( (p - q) / 9 )); done
sysctl debug.xeaccel_iop_xe_async_lost
