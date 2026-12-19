#!/bin/bash
# Engasgo de animacao: a cada 0,5 s mostra quadros/s e, do kernel (debug.xegfx_eb), quantos objetos a GPU usou pela
# primeira vez (binds), quanto tempo custou juntar as paginas deles (v_pages, ms no intervalo) e quantas vezes isso passou
# de 4 ms (lentos). Rode, e durante a medida maximize e volte o Safari/Claude algumas vezes; anote quando fez.
#   bash g15/anim-eb.sh [segundos, padrao 30]      (sem sudo)
N=${1:-30}
eb() { sysctl -n debug.xegfx_eb | tr '|' '\n' | awk '
  NR==1 { binds=$6 } /^ *v_pages /{ vp=$3; vs=$7 } /^ *lookup /{ lk=$3; ls=$7 } /^ *reloc /{ rl=$3 }
  END { print binds, vp, vs, lk, ls, rl }'; }
read -r b0 v0 s0 l0 x0 r0 < <(eb); p0=$(sysctl -n debug.xeaccel_pipe_perform)
echo " t(s)  q/s  binds  v_pages(ms) lentos  lookup(ms) lentos"
end=$(( $(date +%s) + N )); t=0
while [ "$(date +%s)" -lt "$end" ]; do
  sleep 0.5; t=$(echo "$t + 0.5" | bc)
  read -r b1 v1 s1 l1 x1 r1 < <(eb); p1=$(sysctl -n debug.xeaccel_pipe_perform)
  printf "%5s %4d %6d %11.1f %6d %11.1f %6d\n" "$t" $(( (p1-p0)*2 )) $((b1-b0)) "$(echo "($v1-$v0)/1000" | bc -l)" $((s1-s0)) "$(echo "($l1-$l0)/1000" | bc -l)" $((x1-x0))
  b0=$b1; v0=$v1; s0=$s1; l0=$l1; x0=$x1; p0=$p1
done
