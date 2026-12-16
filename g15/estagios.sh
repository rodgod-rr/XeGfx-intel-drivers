#!/bin/bash
# Estagios do XeGfx a mao, um por vez (boot pelo pendrive no modo manual).
#   sudo bash g15/estagios.sh 1     sobe o estagio N (1 a 6) e guarda o log. Va de 1 em 1.
#   sudo bash g15/estagios.sh teste depois do 6: 10 s de calculo na GPU
#   sudo bash g15/estagios.sh metal depois do 6: estagio 7 (acelerador) e Metal na UHD, sem entregar a tela ao XeGfx
# Se um estagio passar de 60 s, o proprio driver provoca um panico (vira relatorio) e reinicia.
export PATH=/usr/bin:/bin:/usr/sbin:/sbin
[ "$(id -u)" = 0 ] || { echo "rode com sudo"; exit 1; }
BA=" $(sysctl -n kern.bootargs) "
case "$BA" in *" -g15xegfx "*|*" -xegfxteste "*) ;; *) echo "este boot nao e o do pendrive do XeGfx"; exit 1;; esac
case "$BA" in *" xegfxboot=1 "*) [ "$(sysctl -n debug.xegfx_stage 2>/dev/null || echo 0)" = 7 ] && ioreg -r -c XeGfxBoot -d1 | grep -q XeGfxBoot && echo "o pendrive esta no modo nativo: os estagios ja rodam sozinhos" && exit 1;; esac   # recusado pela guarda: pode rodar a mao
ioreg -r -c IntelAccelerator -d1 2>/dev/null | grep -q IntelAccelerator && { echo "driver da Apple rodando na UHD: pare (o device-id falso nao entrou)"; exit 1; }
sysctl -n debug.xegfx_stage >/dev/null 2>&1 || kmutil load -b org.watchthelight.XeGfx || exit 1
D=/Library/XeGfx-G15/logs/estagios; mkdir -p "$D"
case "${1:-}" in
  [1-6]) n=$1; at=$(sysctl -n debug.xegfx_stage); [ "$n" = $((at+1)) ] || { echo "estagio atual $at: rode o $((at+1))"; exit 1; }
    sync; sysctl debug.xegfx_wdog=60 >/dev/null; sysctl debug.xegfx_stage=$n >/dev/null;;
  teste) n=teste; sync; sysctl debug.xegfx_wdog=60 >/dev/null; sysctl debug.xegfx_stress=10;;
  metal) n=metal; at=$(sysctl -n debug.xegfx_stage); [ "$at" -ge 6 ] || { echo "estagio atual $at: suba ate o 6 antes"; exit 1; }
    sync; sysctl debug.xegfx_wdog=60 >/dev/null; [ "$at" -ge 7 ] || sysctl debug.xegfx_stage=7 >/dev/null
    for i in $(seq 1 30); do ioreg -r -c NMXAccel -d1 | grep -q NMXAccel && break; sleep 1; done
    ioreg -r -c NMXAccel -d1 | grep -q NMXAccel || { echo "o acelerador nao apareceu"; exit 1; }
    # sem a tela armada o plugin so aceita o nome mtlprobe (o build RELEASE apaga NVMTL_*): o mtlbench roda com esse nome
    B=$(mktemp -d /private/tmp/xegfx-bench.XXXXXX) && cp /Library/XeGfx-G15/mtlbench "$B/mtlprobe" || exit 1
    for t in /Library/XeGfx-G15/mtlprobe "$B/mtlprobe"; do n2=mtlprobe; [ "$t" = "$B/mtlprobe" ] && n2=mtlbench; echo "== $n2"
      "$t" & p=$!; ( sleep 60; kill -9 $p ) >/dev/null 2>&1 & v=$!; disown $v
      wait $p; r=$?; kill $v 2>/dev/null; echo "== $n2 codigo $r"; done 2>&1 | tee "$D/$(date +%Y%m%d-%H%M%S)-metal.txt";;
  *) sed -n 2,6p "$0"; exit 1;;
esac
L="$D/$(date +%Y%m%d-%H%M%S)-$n.log"; sysctl -b debug.xegfx_log > "$L"; chmod -R a+rX /Library/XeGfx-G15/logs; sync
at=$(sysctl -n debug.xegfx_stage); tail -c 1500 "$L"; echo
case $n in teste|metal) true;; *) false;; esac || { [ "$at" = "$n" ] && echo "== estagio $n PASSOU" || echo "== estagio $n FALHOU (parou no $at)"; }
