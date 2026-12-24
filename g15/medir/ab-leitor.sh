#!/bin/bash
# A espera do app passada ao WindowServer (xe-live, segundo numero, 32768), desligada e ligada no mesmo boot: uma janela com texto que cresce e diminui.
# O xe-live volta ao que era no fim, mesmo com Ctrl+C. ~1 minuto; nao mexa no Mac. So mostra ganho a 120 Hz: a 60 quem limita e a tela.
#   sudo bash g15/medir/ab-leitor.sh
#   ENSAIO=1 bash g15/medir/ab-leitor.sh     sem sudo: roda tudo num arquivo de mentira, so para testar o script (a chave nao muda)
set -euo pipefail
R=$(cd "$(dirname "$0")/../.." && pwd); F=/Library/GPUBundles/nvmtl-xe/xe-live; P=/Library/GPUBundles/NVMTLDriverXe.bundle/Contents/MacOS/NVMTLDriverXe; BIT=32768
T=$(mktemp -d /tmp/ab-leitor.XXXXXX); U=${SUDO_USER:-$(id -un)}
if [ -n "${ENSAIO:-}" ]; then cp "$F" "$T/xe-live"; F=$T/xe-live; app() { env "$@"; }
else [ "$(id -u)" = 0 ] || { echo "rode com sudo"; exit 1; }
  grep -aq org.xegfx.nvmtl.reader-waits "$P" || { echo "o plugin instalado nao tem a novidade: instale o pacote e reinicie"; exit 1; }
  app() { launchctl asuser "$(id -u "$U")" sudo -u "$U" env "$@"; }; fi
ANTES=$(cat "$F"); read -r N1 N2 <<<"$ANTES" || true; N2=${N2:-0}
poe() { echo "$1" > "$F.novo"; chmod 644 "$F.novo"; mv -f "$F.novo" "$F"; }   # inteiro de uma vez
trap 'poe "$ANTES"; rm -rf "$T"' EXIT; trap 'exit 130' INT TERM
avisa() { notifyutil -g org.xegfx.nvmtl.reader-waits | awk '{print $NF}'; }   # o WindowServer grava a hora aqui enquanto espera pelos apps
cp "$R/out/zoom-passos" "$T/z"; chmod -R a+rX "$T"
for m in "desligada 0" "ligada $BIT" "ligada $BIT" "desligada 0" "desligada 0" "ligada $BIT"; do set -- $m
  poe "$N1 $(( (N2 & ~BIT) | $2 ))"; sleep 1.3; a=$(avisa)   # o arquivo tem hora em segundos inteiros
  app CENA=texto RITMO=1 "$T/z" 1 2>"$T/erro" > "$T/r" || true; b=$(avisa); [ -s "$T/r" ] || { echo "a janela de teste nao rodou:" >&2; tail -3 "$T/erro" >&2; exit 1; }
  echo "== $1 | WindowServer $([ "$a" != "$b" ] && echo avisa || echo "nao avisa")"; cat "$T/r"
done | tee "$T/tudo" | grep -E '^==|passos|quadros|perdid' | cut -c1-190
O=$R/out/ab-leitor-$(date +%H%M%S).txt; cp "$T/tudo" "$O"; [ -n "${ENSAIO:-}" ] || chown "$U" "$O"; echo "resultado: $O"
