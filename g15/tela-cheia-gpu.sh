#!/bin/bash
# GPU por passada do WindowServer ao entrar e ao sair da tela cheia (janela de teste, sem tocar em nada).
# Usa o "passtime" do plugin (pedido em /tmp) e separa as passadas pela fase que o tela-cheia anota.
#   bash g15/tela-cheia-gpu.sh [voltas, padrao 4] [vazia]      (com sudo so se o log do WindowServer nao puder ser lido)
set -euo pipefail
R=$(cd "$(dirname "$0")/.." && pwd); N=${1:-4}; V=${2:-}; REQ=/tmp/nvmtl-passtime-request; T=$(mktemp -d /tmp/tela-cheia.XXXXXX); export FASE=$T/fase
swiftc -O "$R/g15/medir/tela-cheia.swift" -o "$T/tela-cheia" 2>/dev/null; chmod -R a+rwX "$T"
WS=$(pgrep -x WindowServer | head -1); fim() { rm -f "$REQ"; rm -rf "$T"; }; trap fim EXIT
achar() { ls "/tmp/nvmtl-passtime-$WS.log" 2>/dev/null || find /private/var/folders -name "nvmtl-passtime-$WS.log" 2>/dev/null | head -1; }
echo parado > "$FASE"; touch "$REQ"; chmod 666 "$REQ"; sleep 1.5; LOG=$(achar || true)
[ -n "$LOG" ] && [ -r "$LOG" ] || { echo "log de passadas do WindowServer nao encontrado ou sem leitura: rode com sudo"; exit 1; }
if [ "$(id -u)" = 0 ]; then U=${SUDO_USER:?}; rodar() { launchctl asuser "$(id -u "$U")" sudo -u "$U" env FASE="$FASE" "$@"; }; else rodar() { "$@"; }; fi
rodar "$T/tela-cheia" nativa "$N" $V > "$T/saida" & P=$!
ant=parado; echo "$(wc -l < "$LOG") parado" > "$T/marcas"
while kill -0 $P 2>/dev/null; do [ -e "$REQ" ] || touch "$REQ"
  f=$(cat "$FASE" 2>/dev/null || true); [ -n "$f" ] && [ "$f" != "$ant" ] && { echo "$(wc -l < "$LOG") $f" >> "$T/marcas"; ant=$f; }; sleep 0.02; done
rm -f "$REQ"; sleep 0.5
sed -E 's/ \| (WS|[0-9]+ envios).*//' "$T/saida"
awk 'NR==FNR { l[++m]=$1; f[m]=$2; next } { while (i<m && FNR>l[i+1]) i++; if (!i || $3!="pass") next; F=f[i]; k=F" "$5" fmt "$7" fs "$13
    n[k]++; g[k]+=$9; T[F]+=$9; G[F]+=$11; np[F]++; if (!((F,$2) in c)) { c[F,$2]=1; nc[F]++ } }
  END { for (F in np) printf "== %s: %d command buffers, %.1f passadas e %.2f ms de GPU em cada um (mais %.2f ms entre passadas)\n", F, nc[F], np[F]/nc[F], T[F]/nc[F]/1000, G[F]/nc[F]/1000
    for (k in n) { split(k,a," "); printf "%-7s %5.1f%% da fase | %6.2f ms cada | %5.2f por cb | %s\n", a[1], 100*g[k]/T[a[1]], g[k]/n[k]/1000, n[k]/nc[a[1]], substr(k,length(a[1])+2) | "sort -k1,1 -k2,2rn | awk \"{if (\\$1!=u) {u=\\$1; j=0} if (++j<=9) print}\"" } }' "$T/marcas" "$LOG"
