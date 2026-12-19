#!/bin/bash
# A/B do custo de paginas de objetos novos (engasgo do maximizar/voltar janelas), pacote 039pages ou depois.
# Tres estados, cada um durante N s em que voce maximiza e volta o Safari/Claude varias vezes (no mesmo ritmo):
#   antigo : debug.xegfx_vm_chunk=0  (uma alocacao IOKit por pagina, como antes)
#   bloco  : debug.xegfx_vm_chunk=16 (blocos de 64 KB alocados e zerados de uma vez)
#   reserva: bloco + debug.xegfx_vm_pool=64 (blocos ja zerados guardados por uma thread, fora do quadro)
# Mostra, por estado: quadros/s, objetos ligados, v_pages (ms e lentos > 4 ms) e o custo por tipo (debug.xegfx_pages).
# No fim as chaves voltam ao que eram.
#   sudo bash g15/ab-pages.sh [segundos por estado, padrao 20]
set -euo pipefail
N=${1:-20}
[ "$(id -u)" = 0 ] || { echo "rode com sudo"; exit 1; }
C0=$(sysctl -n debug.xegfx_vm_chunk); P0=$(sysctl -n debug.xegfx_vm_pool)
volta() { sysctl -w debug.xegfx_vm_chunk="$C0" debug.xegfx_vm_pool="$P0" >/dev/null || true; }
trap volta EXIT
eb() { sysctl -n debug.xegfx_eb | tr '|' '\n' | awk 'NR==1{b=$6} /^ *v_pages /{v=$3; s=$7} END{print b, v, s}'; }
pg() { sysctl -n debug.xegfx_pages | tr '|' '\n' | awk 'NR>1{print $1, $3, $5, $7, $9}'; }
mede() {
  local nome=$1 b0 v0 s0 b1 v1 s1 p0 p1 a
  read -r -p "estado $nome: Enter e maximize/volte durante $N s... " _
  read -r b0 v0 s0 < <(eb); p0=$(sysctl -n debug.xeaccel_pipe_perform); a=$(pg)
  sleep "$N"
  read -r b1 v1 s1 < <(eb); p1=$(sysctl -n debug.xeaccel_pipe_perform)
  printf "%-8s quadros/s %4d | binds %5d | v_pages %8.1f ms, lentos %d\n" "$nome" $(( (p1-p0)/N )) $((b1-b0)) \
    "$(echo "($v1-$v0)/1000" | bc -l)" $((s1-s0))
  paste -d' ' <(echo "$a") <(pg) | awk '{ c=$7-$2; u=$8-$3; p=$9-$4; s=$10-$5;
    if (c>0) printf "   %-10s %6d chamadas %9.1f ms %8d paginas %6.2f us/pag  lentos %d\n", $1, c, u/1000, p, (p?u/p:0), s }'
}
echo "mesma janela e mesmo ritmo nos tres estados; $N s cada"
sysctl -w debug.xegfx_vm_pool=0 debug.xegfx_vm_chunk=0 >/dev/null; sleep 2; mede antigo
sysctl -w debug.xegfx_vm_chunk=16 >/dev/null; mede bloco
sysctl -w debug.xegfx_vm_pool=64 >/dev/null; sleep 3; mede reserva
sysctl -n debug.xegfx_pages | tr '|' '\n' | head -1
