#!/bin/bash
# Memoria dos apps presa para a GPU: pagina por pagina (0) contra em blocos (1), chave debug.xegfx_hold_block, no mesmo boot.
# 10 aberturas do Mission Control e 4 idas e voltas de tela cheia por rodada, na ordem 0 1 1 0.
#   sudo bash g15/ab-blocos.sh      ~3 minutos; nao mexa no Mac. No fim (ou com Ctrl+C) a chave volta ao que era.
set -euo pipefail
[ "$(id -u)" = 0 ] || { echo "rode com sudo"; exit 1; }
K=debug.xegfx_hold_block; ANTES=$(sysctl -n $K 2>/dev/null) || { echo "este kext nao tem a chave $K: instale o pacote e reinicie"; exit 1; }
R=$(cd "$(dirname "$0")/.." && pwd); U=${SUDO_USER:?}; O=$R/out/ab-blocos-$(date +%H%M%S).txt
fim() { sysctl -n $K="$ANTES" >/dev/null; echo "chave: $(sysctl -n $K)"; }; trap fim EXIT
usr() { launchctl asuser "$(id -u "$U")" sudo -u "$U" "$@"; }
conta() { { sysctl -n debug.xegfx_eb; sysctl -n debug.xegfx_pages; } | tr '|' '\n' | awk '
  $1=="calls"&&$3=="bufs"{e=$2} $1=="lookup"{l=$3} $1=="up_hold"{u=$5} $1=="hold_runs"{r=$5; g=$7} $1=="hold_segs"{s=$7} $1=="hold_block"{b=$7} END{print e+0,l+0,u+0,r+0,g+0,s+0,b+0}'; }
dif() { python3 -I - "$1" "$2" "$3" <<'P'
import sys
a,b=[list(map(int,x.split())) for x in sys.argv[2:4]]; e,l,u,r,g,s,k=[y-x for x,y in zip(a,b)]; e=max(e,1)
print("%-16s envios %5d | achar memoria %4.0f us/envio, prender %4.0f, registrar %4.0f (%.3f us/pagina) | %4.0f paginas/envio, %.1f juntas por trecho, %d blocos feitos"%(sys.argv[1],e,l/e,u/e,r/e,r/max(g,1),g/e,g/max(s,1),k))
P
}
[ -x "$R/out/tela-cheia" ] || { echo "falta out/tela-cheia"; exit 1; }
for v in 0 1 1 0; do
  sysctl -n $K=$v >/dev/null; sleep 2; echo "== blocos $v"
  c0=$(conta); for i in 1 2 3 4 5 6 7 8 9 10; do usr open -a 'Mission Control'; sleep 1; usr open -a 'Mission Control'; sleep 1; done; dif "mission control" "$c0" "$(conta)"
  c0=$(conta); usr "$R/out/tela-cheia" nativa 4 | grep 'q/s' | cut -c1-100; dif "tela cheia" "$c0" "$(conta)"; sysctl debug.xeaccel_iop_xe_async_lost
done 2>&1 | tee "$O"; chown "$U" "$O"
