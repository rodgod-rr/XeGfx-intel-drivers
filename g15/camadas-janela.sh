#!/bin/bash
# Camadas que o WindowServer pinta ao redesenhar cada janela durante a tela cheia: mistura e posicao de cada desenho.
# Liga o registro do plugin (xe-live 128 + 4096, 400 desenhos por vez) no comeco de cada transicao. No fim o xe-live volta ao que era.
#   sudo bash g15/camadas-janela.sh [voltas=4]      ~25 s, com o video tocando, sem mexer no Mac
set -u; R=$(cd "$(dirname "$0")/.." && pwd); F=${XE_LIVE:-/Library/GPUBundles/nvmtl-xe/xe-live}; N=${1:-4}; T=$(mktemp -d /tmp/camadas.XXXXXX); export FASE=$T/fase
ANTES=; [ -f "$F" ] && ANTES=$(cat "$F"); BASE=$(( ${ANTES:-1979736064} & ~4224 )); H=$(date +%s); I=$(date '+%Y-%m-%d %H:%M:%S'); WS=$(pgrep -x WindowServer)
# o plugin so rele quando a hora do arquivo muda, em segundos inteiros: cada gravacao leva uma hora diferente
poe() { echo "$1" > "$F.novo" && chmod 644 "$F.novo" && H=$((H + 1)) && touch -t "$(date -r $H +%Y%m%d%H%M.%S)" "$F.novo" && mv -f "$F.novo" "$F"; }
fim() { if [ -n "$ANTES" ]; then poe "$ANTES"; else rm -f "$F"; fi; rm -rf "$T"; echo "xe-live: ${ANTES:-sem arquivo}"; }; trap fim EXIT; trap 'exit 130' INT TERM
swiftc -O "$R/g15/medir/tela-cheia.swift" -o "$T/tela-cheia" 2>/dev/null || exit 1; echo parado > "$FASE"; chmod -R a+rwX "$T"
if [ "$(id -u)" = 0 ]; then U=${SUDO_USER:?}; launchctl asuser "$(id -u "$U")" sudo -u "$U" env FASE="$FASE" "$T/tela-cheia" nativa "$N" > "$T/saida" & else "$T/tela-cheia" nativa "$N" > "$T/saida" & fi
P=$!; ant=parado; lig=0
while kill -0 $P 2>/dev/null; do f=$(cat "$FASE" 2>/dev/null)
  if [ "$f" != "$ant" ]; then if [ "$f" = parado ]; then poe "$BASE"; else poe $((BASE + 4224)); lig=$((lig + 1)); fi; ant=$f; fi; sleep 0.03; done
poe "$BASE"; sleep 1
O=$R/out/camadas-$(date +%H%M%S).txt
/usr/bin/log show --start "$I" --style compact --predicate "processID == $WS AND eventMessage CONTAINS 'xe-pass'" 2>/dev/null | grep -o 'xe-pass.*' > "$O"
[ -z "${SUDO_UID:-}" ] || chown "$SUDO_UID:$SUDO_GID" "$O"
echo "registro ligado $lig vezes, $(grep -c 'xe-pass draw' "$O") desenhos, $(grep -c 'tgt 1339x851' "$O") na janela do Safari; gravado em $O"
