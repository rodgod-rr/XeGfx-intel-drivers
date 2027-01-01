#!/bin/bash
# Desliga e religa a GPU com o Mac acordado (debug.xegfx_pm_test), com um programa usando a GPU ao mesmo tempo: 3 vezes guardando o estado e 3
# apagando a GPU no meio, como num repouso que corta a energia. Depois 5 vezes com programas fechados enquanto ela esta desligada (issue 64: o GuC
# recusava encerra-los e a GPU nunca mais ficava livre). A tela para por uma fracao de segundo a cada vez. Salve o trabalho antes. ~45 s.
#   sudo bash g15/medir/gpu-religa.sh
R=$(cd "$(dirname "$0")/../.." && pwd); [ "$(id -u)" = 0 ] && [ -n "$SUDO_USER" ] || { echo "rode com sudo"; exit 1; }
[ -x "$R/out/gpu-religa" ] && [ -x "$R/out/amostras" ] || { echo "falta out/gpu-religa ou out/amostras (compilar: ver o topo dos .m)"; exit 1; }
v() { sysctl -n "debug.$1" 2>/dev/null; }; [ -n "$(v xegfx_pm_info)" ] || { echo "este XeGfx.kext ainda nao tem o teste"; exit 1; }
como() { sudo -u "$SUDO_USER" "$@" 2>/dev/null; }; O=$R/out/gpu-religa-$(date +%H%M%S).txt
{ date; kextstat -l 2>/dev/null | grep -i 'xegfx' | awk '{print $6,$7}'; echo "antes: $(v xegfx_pm_info)"; echo "perdidos $(v xeaccel_iop_xe_async_lost)"
  for m in 1 2; do [ $m = 1 ] && echo "== guardando o estado" || echo "== apagando a GPU no meio"; sync
    como "$R/out/gpu-religa" 9 & p=$!; sleep 2
    for i in 1 2 3; do sysctl -w debug.xegfx_pm_test=$m >/dev/null 2>&1 && x=ok || x="FALHOU ($(v xegfx_pm_test))"; echo "  vez $i: $x | $(v xegfx_pm_info)"; sleep 1.5; done
    wait $p; echo "  imagens: $(como "$R/out/amostras" | tail -1)"; [ "$x" = ok ] || break; done
  if [ "$x" = ok ]; then echo "== programas fechados com a GPU desligada"; n0=$(v xegfx_log | grep -c 'was action 0x4503')
    for i in 1 2 3 4 5; do for k in 1 2 3; do como "$R/out/gpu-religa" 30 >/dev/null & done; sleep 1.5; sysctl -w debug.xegfx_pm_test=1 >/dev/null 2>&1 & t=$!; sleep 0.03
      pkill -9 -x gpu-religa; wait $t && x=ok || x="FALHOU ($(v xegfx_pm_test))"; echo "  vez $i: $x"; sleep 1; [ "$x" = ok ] || break; done; wait 2>/dev/null
    echo "  recusas do GuC: $(( $(v xegfx_log | grep -c 'was action 0x4503') - n0 )) (tem de ser 0) | imagens: $(como "$R/out/amostras" | tail -1)"; fi
  echo "depois: $(v xegfx_pm_info)"; echo "perdidos $(v xeaccel_iop_xe_async_lost) | $(v xegfx_freq)"; v xegfx_log | grep -E 'xegfx: sleep|GuC firmware|wedged|ERROR' | tail -14; } | tee "$O"
chown "$SUDO_USER" "$O"; echo "gravado em $O"
