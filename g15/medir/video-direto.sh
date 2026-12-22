#!/bin/bash
# Copia direta do video sob carga: 3 decodificadores abrindo e fechando, com a rolagem animando a tela.
#   video-direto.sh <xevtmovtest> <video.mp4> [segundos=22]      conta os quadros da tela perdidos, com e sem a copia direta
T="$1"
V="$2"
N="${3:-22}"
R="$(dirname "$0")/../../out/rolagem"

perdidos() { sysctl -n debug.xeaccel_iop_xe_async_lost; }

decodifica() {  # modo, quadros por abertura
  local fim=$(( $(date +%s) + N )) n=0
  while [ "$(date +%s)" -lt "$fim" ]; do
    NOMD5=1 XEVIDEO_DIRECT="$1" LIMIT="$2" perl -e 'alarm 20; exec @ARGV' "$T" "$V" ours /dev/null 2>/dev/null | tail -1
    n=$((n + 1))
  done | awk -v q="$2" '{ if ($3 + 0 > m) m = $3 + 0; n++; e += $(NF-1) } END { printf "  %d quadros: %d aberturas, pior media %.2f ms/quadro, %d erros\n", q, n, m, e }'
}

for modo in 1 0; do
  antes=$(perdidos)
  "$R" "$N" >/dev/null 2>&1 &
  decodifica "$modo" 60 &
  decodifica "$modo" 100 &
  decodifica "$modo" 140 &
  wait
  echo "direto=$modo: quadros da tela perdidos $(( $(perdidos) - antes )), maior espera desde o boot $(sysctl -n debug.xeaccel_iop_xe_async_us_max) us"
done
