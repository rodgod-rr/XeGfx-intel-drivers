#!/bin/bash
# Engasgo de animacao: a cada 0,5 s mostra quadros/s e, do kernel (debug.xegfx_eb), quantos objetos a GPU usou pela
# primeira vez (binds), quanto tempo custou juntar as paginas deles (v_pages, ms no intervalo) e quantas vezes isso passou
# de 4 ms (lentos). Rode, e durante a medida maximize e volte o Safari/Claude algumas vezes; anote quando fez.
#   bash g15/anim-eb.sh [segundos, padrao 30]      (sem sudo)
N=${1:-30}
eb() { sysctl -n debug.xegfx_eb | tr '|' '\n' | awk '
  NR==1 { binds=$6 } /^ *v_pages /{ vp=$3; vs=$7 } /^ *lookup /{ lk=$3; ls=$7 } /^ *reloc /{ rl=$3 }
  END { print binds, vp, vs, lk, ls, rl }'; }
pg() { sysctl -n debug.xegfx_pages 2>/dev/null | tr '|' '\n' | awk 'NR>1{print $1, $3, $5, $7, $9}'; }
read -r b0 v0 s0 l0 x0 r0 < <(eb); p0=$(sysctl -n debug.xeaccel_pipe_perform); g0=$(pg)
echo " t(s)  q/s  binds  v_pages(ms) lentos  lookup(ms) lentos"
end=$(( $(date +%s) + N )); t=0
while [ "$(date +%s)" -lt "$end" ]; do
  sleep 0.5; t=$(echo "$t + 0.5" | bc)
  read -r b1 v1 s1 l1 x1 r1 < <(eb); p1=$(sysctl -n debug.xeaccel_pipe_perform)
  printf "%5s %4d %6d %11.1f %6d %11.1f %6d\n" "$t" $(( (p1-p0)*2 )) $((b1-b0)) "$(echo "($v1-$v0)/1000" | bc -l)" $((s1-s0)) "$(echo "($l1-$l0)/1000" | bc -l)" $((x1-x0))
  b0=$b1; v0=$v1; s0=$s1; l0=$l1; x0=$x1; p0=$p1
done
# 039pages em diante: custo por tipo de objeto no periodo todo (debug.xegfx_pages)
if [ -n "$g0" ]; then
  echo "por tipo ($(sysctl -n debug.xegfx_pages | tr '|' '\n' | head -1 | sed 's/ *$//')):"
  paste -d' ' <(echo "$g0") <(pg) | awk '{ c=$7-$2; u=$8-$3; p=$9-$4; s=$10-$5;
    if (c>0) printf "   %-10s %6d chamadas %9.1f ms %8d paginas %6.2f us/pag  lentos %d\n", $1, c, u/1000, p, (p?u/p:0), s }'
fi
