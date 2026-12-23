#!/bin/bash
# Primeiro teste da tela em blocos ("X"): o monitor mostra por 5 segundos uma copia do quadro em blocos, e volta sozinho.   sudo bash g15/tela-blocos-teste.sh
# Tambem anota como o WindowServer usa as superficies da tela (xe-live, segundo numero, bit 16). ~1 minuto. No fim tudo volta ao que era.
set -euo pipefail
[ "$(id -u)" = 0 ] || { echo "rode com sudo"; exit 1; }
R=$(cd "$(dirname "$0")/.." && pwd); F=/Library/GPUBundles/nvmtl-xe/xe-live; U=${SUDO_USER:?}; T=$(mktemp -d /tmp/blocos.XXXXXX)
K=/Library/Extensions/XeGfxAccel.kext/Contents/MacOS/XeGfxAccel   # a kext com a novidade tem de ser a instalada E a carregada
CARREGADAS=$(kmutil showloaded --list-only 2>/dev/null || true); ID=$(dwarfdump --uuid "$K" | awk '{print $2}')
grep -aq xeaccel_iop_xe_tile_ok "$K" && [ -n "$ID" ] && [[ "$CARREGADAS" == *"$ID"* ]] ||
  { echo "a kext carregada nao tem a novidade: instale o pacote e reinicie"; exit 1; }
[ -f "$F" ] || { echo "falta o arquivo $F"; exit 1; }
ANTES=$(cat "$F"); read -r N1 N2 <<<"$ANTES" || true; N2=${N2:-0}; INI=$(date '+%Y-%m-%d %H:%M:%S'); FLIP=$(sysctl -n debug.xeaccel_iop_xe_flip)
poe() { echo "$1" > "$F.novo"; chmod 644 "$F.novo"; mv -f "$F.novo" "$F"; }
fim() { poe "$ANTES"; sysctl debug.xeaccel_iop_xe_flip="$FLIP" >/dev/null 2>&1 || true; rm -rf "$T"; }; trap fim EXIT
swiftc -O "$R/g15/medir/tela-cheia.swift" -o "$T/tela-cheia" 2>/dev/null; chmod -R a+rX "$T"
echo "1. anotando o uso da tela (uma janela vai entrar e sair da tela cheia)"
poe "$N1 $((N2 | 16))"; sleep 1.3
launchctl asuser "$(id -u "$U")" sudo -u "$U" "$T/tela-cheia" nativa 3 >/dev/null || true
for i in 1 2 3 4 5 6; do printf '.'; sleep 1; done; echo
poe "$ANTES"
echo "2. a tela vai CONGELAR por 5 segundos. A imagem congelada tem de ser igual a esta: sem listras, sem quadrados fora do lugar."
for i in 5 4 3 2 1; do printf '%s... ' $i; sleep 1; done; echo
sysctl debug.xeaccel_iop_xe_flip=0 >/dev/null; sleep .3; echo "copia ligada"; sleep .3
sysctl debug.xeaccel_flip_test=17 >/dev/null
for i in 1 2 3 4 5 6 7; do echo "congelada: se voce le isto e a tela esta inteira, deu certo ($i)"; sleep 1; done
sysctl debug.xeaccel_iop_xe_flip="$FLIP" >/dev/null; echo "de volta"; sleep 1
O=$R/out/tela-blocos-$(date +%H%M%S).txt
{ sysctl debug.xeaccel_flip_test_ok debug.xeaccel_flip_test_refused debug.xeaccel_iop_xe_flip debug.xeaccel_iop_xe_async_lost
  /usr/bin/log show --start "$INI" --info --style compact --predicate '(process == "kernel" AND (eventMessage CONTAINS "flip test" OR eventMessage CONTAINS "scanout flip")) OR (process == "WindowServer" AND eventMessage CONTAINS "surf-diag")' 2>/dev/null | awk 'NR>1' | cut -c12-; } > "$O"
chown "$U" "$O"; grep -E 'flip_test|flip test' "$O" | cut -c1-200 | sort -u
echo "resultado: $O"
