#!/bin/bash
# Consumo e temperatura do uso leve, etapa por etapa, SEM sudo. Rode no app Terminal (nao no painel do Claude, que e fechado no meio):
#   bash g15/consumo-etapas.sh          (~5 min)
#   bash g15/consumo-etapas.sh agora    (so uma leitura de 20 s)
R=$(cd "$(dirname "$0")/.." && pwd); D=$(mktemp -d); trap 'rm -rf "$D"' EXIT
clang -O1 -o "$D/pkgc" "$R/../../tools/macos-pkgc.c" -framework CoreFoundation -lIOReport 2>/dev/null || { echo "nao compilou tools/macos-pkgc.c"; exit 1; }
O=$R/out/consumo-$(date +%H%M%S).txt; mkdir -p "$R/out"
conta() { echo "$(sysctl -n debug.xeaccel_iop_ok) $(sysctl -n debug.xegfx_eb | awk '{print $2, $4; exit}') $(ps -o time= -p "$(pgrep -x WindowServer)" | awk -F: '{print $1*60+$2}')"; }
mede() { # nome, segundos
    local a b; a=$(conta)
    "$D/pkgc" "$2" > "$D/w" 2>/dev/null & local p=$! i; : > "$D/f"
    for ((i = 0; i < $2; i++)); do sysctl -n debug.xegfx_freq | awk '{print $2}' >> "$D/f"; sleep 1; done; wait $p; b=$(conta)
    local t; t=$(ioreg -r -c G15Fan -d 1 | sed -n 's/.*"0x01"=\([0-9]*\).*/\1/p')
    awk -v n="$1" -v s="$2" -v t="$t" -v f="$(awk '{s+=$1} END{print int(s/NR)}' "$D/f")" '/PKG_ENERGY_STATUS/{e=$NF} /PP0_ENERGY/{a=$NF} /PP1_ENERGY/{g=$NF} /PKG_C2_RES/{c=$NF} /GT_C0_ANY/{u=$NF}
        END{printf "%-26s pacote %5.1f W | nucleos %5.1f | GPU %4.1f | resto %4.1f | GPU ativa %3.0f%% a %4d MHz | C2 %3.0f%% | CPU %d C\n",n,e/16384/s,a/16384/s,g/16384/s,(e-a-g)/16384/s,100*u/(s*2.6112e9),f,100*c/(s*2.6112e9),t}' "$D/w" | tee -a "$O"
    echo "$a $b $2" | awk '{s=$9; e=$6-$2; printf "    tela composta %.0f vezes/s | %.0f envios/s, %.0f objetos cada | WindowServer %.0f%% de um nucleo\n",($5-$1)/s,e/s,(e?($7-$3)/e:0),100*($8-$4)/s}' | tee -a "$O"
    ps -Ao pcpu,comm -r | sed -n 2,6p | awk '{c=$1; $1=""; n=split($0,p,"/"); printf "    %5s%% %s\n",c,p[n]}' >> "$O"; }
[ "$1" = agora ] && { mede agora 20; exit; }
etapa() { printf '\n%s\nPressione Enter quando estiver pronto. ' "$2"; read -r _; echo "esperando 30 s e medindo 20 s..."; sleep 30; mede "$1" 20; }
etapa "Claude + YouTube tocando" "1) Claude e Safari com o YouTube TOCANDO, como voce usa."
etapa "Claude + YouTube pausado" "2) PAUSE o video. Nao mexa em mais nada."
etapa "Claude sozinho, parado"   "3) Feche o Safari e o WhatsApp. Deixe so o Claude na tela, sem nada rodando nele."
etapa "so YouTube tocando"       "4) FECHE o Claude (Cmd+Q) e abra o Safari com o YouTube TOCANDO."
etapa "nada aberto"              "5) Feche tambem o Safari. So o Terminal fica aberto."
echo; echo "gravado em $O. Abra o Claude e me avise."
