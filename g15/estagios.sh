#!/bin/bash
# Estagios do XeGfx a mao, um por vez (boot pelo pendrive no modo manual).
#   sudo bash g15/estagios.sh 1     sobe o estagio N (1 a 6) e guarda o log. Va de 1 em 1.
#   sudo bash g15/estagios.sh teste depois do 6: 10 s de calculo na GPU
# Se um estagio passar de 60 s, o proprio driver provoca um panico (vira relatorio) e reinicia.
export PATH=/usr/bin:/bin:/usr/sbin:/sbin
[ "$(id -u)" = 0 ] || { echo "rode com sudo"; exit 1; }
BA=" $(sysctl -n kern.bootargs) "
case "$BA" in *" -g15xegfx "*) ;; *) echo "este boot nao e o do pendrive do XeGfx"; exit 1;; esac
case "$BA" in *" xegfxboot=1 "*) echo "o pendrive esta no modo nativo: os estagios ja rodam sozinhos"; exit 1;; esac
ioreg -r -c IntelAccelerator -d1 2>/dev/null | grep -q IntelAccelerator && { echo "driver da Apple rodando na UHD: pare (o device-id falso nao entrou)"; exit 1; }
sysctl -n debug.xegfx_stage >/dev/null 2>&1 || kmutil load -b org.watchthelight.XeGfx || exit 1
D=/Library/XeGfx-G15/logs/estagios; mkdir -p "$D"
case "${1:-}" in
  [1-6]) n=$1; at=$(sysctl -n debug.xegfx_stage); [ "$n" = $((at+1)) ] || { echo "estagio atual $at: rode o $((at+1))"; exit 1; }
    sync; sysctl debug.xegfx_wdog=60 >/dev/null; sysctl debug.xegfx_stage=$n >/dev/null;;
  teste) n=teste; sync; sysctl debug.xegfx_wdog=60 >/dev/null; sysctl debug.xegfx_stress=10;;
  *) sed -n 2,5p "$0"; exit 1;;
esac
L="$D/$(date +%Y%m%d-%H%M%S)-$n.log"; sysctl -b debug.xegfx_log > "$L"; chmod -R a+rX /Library/XeGfx-G15/logs; sync
at=$(sysctl -n debug.xegfx_stage); tail -c 1500 "$L"; echo
[ "$n" = teste ] || { [ "$at" = "$n" ] && echo "== estagio $n PASSOU" || echo "== estagio $n FALHOU (parou no $at)"; }
