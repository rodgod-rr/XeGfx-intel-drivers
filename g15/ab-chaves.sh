#!/bin/bash
# Compara dois valores do xe-live no mesmo boot, com o teste de janelas inteiro (g15/medir/transicoes.sh), na ordem A B B A.
#   sudo bash g15/ab-chaves.sh A B      ~4 minutos; nao mexa no Mac. No fim (ou com Ctrl+C) o xe-live volta ao que era.
set -euo pipefail
[ "$(id -u)" = 0 ] || { echo "rode com sudo"; exit 1; }
A=${1:?valor A}; B=${2:?valor B}; case "$A$B" in *[!0-9]*) echo "os valores sao numeros"; exit 1;; esac
R=$(cd "$(dirname "$0")/.." && pwd); F=/Library/GPUBundles/nvmtl-xe/xe-live; U=${SUDO_USER:?}; ANTES=; [ -f "$F" ] && ANTES=$(cat "$F")
poe() { echo "$1" > "$F.novo"; chmod 644 "$F.novo"; mv -f "$F.novo" "$F"; }
fim() { sleep 1.1; if [ -n "$ANTES" ]; then poe "$ANTES"; else rm -f "$F"; fi; echo "xe-live: $(cat "$F" 2>/dev/null || echo nenhum)"; }; trap fim EXIT
for v in "$A" "$B" "$B" "$A"; do poe "$v"; sleep 1.5; echo "== $v"
  launchctl asuser "$(id -u "$U")" sudo -u "$U" bash "$R/g15/medir/transicoes.sh" "ab-$v" | grep -E 'parado|q/s|async' | cut -c1-120; done
cd "$R/out"; for v in "$A" "$B"; do set -- $(ls -t transicoes-*-ab-"$v".txt | head -2); python3 -I "$R/g15/medir/transicoes-compara.py" "$1" "$2"; done
