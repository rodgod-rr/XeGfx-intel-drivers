#!/bin/bash
# Compara dois tamanhos (MB) da reserva de memoria pronta do XeGfx (debug.xegfx_vm_pool) no mesmo boot, com o teste de
# janelas (g15/medir/transicoes.sh) e 4 aberturas do Mission Control, na ordem A B B A.
#   sudo bash g15/ab-reserva.sh [64 256]      ~7 minutos; nao mexa no Mac. No fim (ou com Ctrl+C) volta ao que era.
set -euo pipefail
[ "$(id -u)" = 0 ] || { echo "rode com sudo"; exit 1; }
A=${1:-64}; B=${2:-256}; case "$A$B" in *[!0-9]*) echo "os valores sao MB"; exit 1;; esac
[ "$A" -le 1024 ] && [ "$B" -le 1024 ] || { echo "no maximo 1024 MB"; exit 1; }
R=$(cd "$(dirname "$0")/.." && pwd); U=${SUDO_USER:?}; ANTES=$(sysctl -n debug.xegfx_vm_pool)
O=$R/out/ab-reserva-$(date +%H%M%S).txt
fim() { sysctl -n debug.xegfx_vm_pool="$ANTES" >/dev/null; echo "reserva: $(sysctl -n debug.xegfx_vm_pool) MB"; }; trap fim EXIT
usr() { launchctl asuser "$(id -u "$U")" sudo -u "$U" "$@"; }
conta() { { sysctl -n debug.xegfx_eb; sysctl -n debug.xegfx_pages; } | tr '|' '\n' | awk '
  $1=="calls"&&$3=="bufs"{e=$2} $1=="lookup"{l=$3} $1=="vp_shmem"{s=$5; sl=$9} $1=="pool_take"{t=$7} $1=="pool_new"{n=$7} END{print e+0,l+0,s+0,sl+0,t+0,n+0}'; }
dif() { python3 -I - "$1" "$2" "$3" <<'P'
import sys
a,b=[list(map(int,x.split())) for x in sys.argv[2:4]]; d=[y-x for x,y in zip(a,b)]
print("%-16s envios %5d | achar memoria %6.0f us/envio | juntar paginas %5.0f us/envio, lentas %d | paginas da reserva %d, repostas %d"%(sys.argv[1],d[0],d[1]/max(d[0],1),d[2]/max(d[0],1),d[3],d[4],d[5]))
P
}
for v in "$A" "$B" "$B" "$A"; do
  sysctl -n debug.xegfx_vm_pool="$v" >/dev/null; sleep 4; echo "== $v MB (prontos: $(sysctl -n debug.xegfx_pages | grep -oE 'clean_pages [0-9]+' | awk '{printf "%.0f MB", $2/256}'))"
  c0=$(conta); for i in 1 2 3 4; do usr open -a 'Mission Control'; sleep 1.1; usr open -a 'Mission Control'; sleep 1.1; done; dif "mission control" "$c0" "$(conta)"
  c0=$(conta); usr bash "$R/g15/medir/transicoes.sh" "res-$v" | grep -E 'parado|q/s|async' | cut -c1-120; dif "janelas" "$c0" "$(conta)"
done 2>&1 | tee "$O"
cd "$R/out"; for v in "$A" "$B"; do set -- $(ls -t transicoes-*-res-"$v".txt | head -2); python3 -I "$R/g15/medir/transicoes-compara.py" "$1" "$2"; done 2>&1 | tee -a "$O"
chown "$U" "$O"
