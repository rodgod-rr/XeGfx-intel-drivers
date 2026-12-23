#!/bin/bash
# "Host keep" do plugin (xe-live, bit 2097152): guardar por 1,5 s a textura feita sobre a memoria de uma superficie, em vez de
# prender essa memoria de novo a cada embrulho. Mission Control e tela cheia, na ordem 0 1 1 0, no mesmo boot.
#   sudo bash g15/ab-guardar.sh      ~1,5 minuto; nao mexa no Mac. No fim (ou com Ctrl+C) tudo volta ao que era.
set -euo pipefail
[ "$(id -u)" = 0 ] || { echo "rode com sudo"; exit 1; }
R=$(cd "$(dirname "$0")/.." && pwd); U=${SUDO_USER:?}; O=$R/out/ab-guardar-$(date +%H%M%S).txt
F=/Library/GPUBundles/nvmtl-xe/xe-live; BIT=2097152; K=debug.xegfx_hold_block; ANTES=$(cat "$F" 2>/dev/null || true); HB=$(sysctl -n $K 2>/dev/null || true)
[ -n "$ANTES" ] || { echo "sem $F: nao sei quais chaves manter"; exit 1; }
read -r V1 RESTO <<< "$ANTES"
poe() { echo "$1" > "$F.novo"; chmod 644 "$F.novo"; mv -f "$F.novo" "$F"; }
fim() { poe "$ANTES"; [ -z "$HB" ] || sysctl -n $K="$HB" >/dev/null; echo "xe-live: $(cat "$F")"; }; trap fim EXIT
usr() { launchctl asuser "$(id -u "$U")" sudo -u "$U" "$@"; }
conta() { { sysctl -n debug.xegfx_eb; sysctl -n debug.xegfx_pages; sysctl -n debug.xeaccel_drm_calls | grep '^WindowServer'; } | tr '|' '\n' | awk '
  $1=="calls"&&$3=="bufs"{e=$2; b=$4} $1=="lookup"{l=$3} $1=="reloc"{r=$3} $1=="submit"{s=$3} $1=="up_hold"{h=$3; g=$7} /0x73 n/{u=$(NF-2)} END{print e+0,b+0,l+0,r+0,s+0,h+0,g+0,u+0}'; }
cpu() { ps -o time= -p "$(pgrep -x WindowServer)" | awk -F'[:.]' '{print ($1*60+$2)*100+$3}'; }
dif() { python3 -I - "$@" <<'P'
import sys
a,b=[list(map(int,x.split())) for x in sys.argv[2:4]]; e,bu,l,r,s,h,g,u=[y-x for x,y in zip(a,b)]; e=max(e,1)
print("%-16s envios %4d | objetos novos %4d | preso %5.0f MB em %d vezes | por envio: %3.0f objetos, achar %3.0f us, ligar %3.0f us | WindowServer %.2f s de CPU"%(sys.argv[1],e,u,g/256,h,bu/e,l/e,r/e,int(sys.argv[4])/100))
P
}
[ -z "$HB" ] || sysctl -n $K=1 >/dev/null
for v in 0 1 1 0; do
  poe "$(( v ? V1 | BIT : V1 & ~BIT ))${RESTO:+ $RESTO}"; sleep 2; echo "== guardar $v"
  c0=$(conta); p0=$(cpu); for i in 1 2 3 4 5; do usr open -a 'Mission Control'; sleep 0.9; usr open -a 'Mission Control'; sleep 0.9; done; dif "mission control" "$c0" "$(conta)" $(( $(cpu) - p0 ))
  c0=$(conta); p0=$(cpu); usr "$R/out/tela-cheia" nativa 2 | grep 'q/s' | cut -c1-100; dif "tela cheia" "$c0" "$(conta)" $(( $(cpu) - p0 )); sysctl debug.xeaccel_iop_xe_async_lost
done 2>&1 | tee "$O"; chown "$U" "$O"
