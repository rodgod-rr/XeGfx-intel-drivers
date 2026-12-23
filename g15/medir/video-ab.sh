#!/bin/bash
# Mede o video que ja esta tocando, sem sudo: 3 x 10 s de consumo, uso da GPU e custo por composicao. video-ab.sh <rotulo>
cd "$(dirname "$0")/../.."; O=out/video-ab-$(date +%H%M%S)-${1:-x}.txt
{ date; cat /Library/XeGfx-G15/VERSAO; cat /Library/GPUBundles/nvmtl-xe/xe-live 2>/dev/null || echo "chaves padrao"
b() { sysctl -n debug.xegfx_busy; sysctl -n debug.xegfx_freq; sysctl -n debug.xeaccel_iop_ok; }
for i in 1 2 3; do A=$(b); F=; for k in 1 2 3 4 5 6 7 8 9 10; do sleep 1; F="$F $(sysctl -n debug.xegfx_freq | awk '{print $2}')"; done; B=$(b)
printf '%s\n%s\n%s\n' "$A" "$B" "$F" | python3 -I -c '
import sys
l=sys.stdin.read().split("\n"); p=lambda s:dict(zip(s.split()[::2],map(int,s.split()[1::2]))) 
a,b=p(l[0]),p(l[3]); t=(b["now"]-a["now"])/1e9; n=int(l[5])-int(l[2]); f=[int(x) for x in l[6].split()]; r=(b["render"]-a["render"])/1e6; m=sum(f)/len(f)
print("GPU 3D %.0f%% video %.0f%% | %.1f composicoes/s | %.2f ms de GPU por composicao | clock medio %.0f MHz | %.2f milhoes de ciclos por composicao"%(r/t/10,(b["video"]-a["video"])/1e7/t,n/t,r/n,m,r/n*m/1000))'; done
bash g15/consumo-etapas.sh agora 2>&1 | tail -2
top -l 2 -n 6 -o cpu -s 3 -stats command,cpu | tail -6; } | tee "$O"
