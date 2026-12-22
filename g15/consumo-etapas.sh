#!/bin/bash
# Consumo e temperatura do uso leve, etapa por etapa, SEM sudo. Rode no app Terminal (nao no painel do Claude, que e fechado no meio):
#   bash g15/consumo-etapas.sh          (~4 min)
#   bash g15/consumo-etapas.sh agora    (so uma leitura de 20 s)
R=$(cd "$(dirname "$0")/.." && pwd); D=$(mktemp -d); trap 'rm -rf "$D"' EXIT
clang -O1 -o "$D/pkgc" "$R/../../tools/macos-pkgc.c" -framework CoreFoundation -lIOReport 2>/dev/null || { echo "nao compilou tools/macos-pkgc.c"; exit 1; }
O=$R/out/consumo-$(date +%H%M%S).txt; mkdir -p "$R/out"
mede() { # nome, segundos
    "$D/pkgc" "$2" > "$D/w" 2>/dev/null & local p=$! i; : > "$D/f"
    for ((i = 0; i < $2; i++)); do sysctl -n debug.xegfx_freq | awk '{print $2}' >> "$D/f"; sleep 1; done; wait $p
    local t; t=$(ioreg -r -c G15Fan -d 1 | sed -n 's/.*"0x01"=\([0-9]*\).*/\1/p')
    awk -v n="$1" -v s="$2" -v t="$t" -v f="$(awk '{s+=$1} END{print int(s/NR)}' "$D/f")" '/PKG_ENERGY_STATUS/{e=$NF} /PP0_ENERGY/{a=$NF} /PP1_ENERGY/{g=$NF} /PKG_C2_RES/{c=$NF} /GT_C0_ANY/{u=$NF}
        END{printf "%-26s pacote %5.1f W | nucleos %5.1f | GPU %4.1f | resto %4.1f | GPU ativa %3.0f%% a %4d MHz | C2 %3.0f%% | CPU %d C\n",n,e/16384/s,a/16384/s,g/16384/s,(e-a-g)/16384/s,100*u/(s*2.6112e9),f,100*c/(s*2.6112e9),t}' "$D/w" | tee -a "$O"
    ps -Ao pcpu,comm -r | sed -n 2,6p | awk '{c=$1; $1=""; n=split($0,p,"/"); printf "    %5s%% %s\n",c,p[n]}' >> "$O"; }
[ "$1" = agora ] && { mede agora 20; exit; }
etapa() { printf '\n%s\nPressione Enter quando estiver pronto. ' "$2"; read -r _; echo "esperando 30 s e medindo 20 s..."; sleep 30; mede "$1" 20; }
etapa "Claude + YouTube tocando" "1) Claude e Safari com o YouTube TOCANDO, como voce usa."
etapa "Claude + YouTube pausado" "2) PAUSE o video. Nao mexa em mais nada."
etapa "so YouTube tocando"       "3) Volte o video a tocar e FECHE o Claude (Cmd+Q)."
etapa "nada aberto"              "4) Feche tambem o Safari."
echo; echo "gravado em $O. Abra o Claude e me avise."
