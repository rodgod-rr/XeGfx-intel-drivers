#!/bin/bash
# Rolagem com a reserva de memoria e o clock minimo mudados um por vez, no mesmo boot, na ordem A B C C B A.
#   sudo bash g15/ab-rolagem.sh      ~1,5 minuto; nao mexa no Mac. No fim (ou com Ctrl+C) tudo volta ao que era.
set -euo pipefail
[ "$(id -u)" = 0 ] || { echo "rode com sudo"; exit 1; }
R=$(cd "$(dirname "$0")/.." && pwd); U=${SUDO_USER:?}; O=$R/out/rolagem-$(date +%H%M%S).txt
[ -x "$R/out/rolagem" ] || { echo "falta compilar: swiftc -O g15/medir/rolagem.swift -o out/rolagem"; exit 1; }
P0=$(sysctl -n debug.xegfx_vm_pool); M0=$(sysctl -n debug.xegfx_freq | sed -n 's/.* min \([0-9]*\).*/\1/p'); [ -n "$P0" ] && [ -n "$M0" ]
poe() { sysctl debug.xegfx_vm_pool="$1" debug.xegfx_freq_min="$2" >/dev/null; }
fim() { poe "$P0" "$M0"; echo "de volta: reserva $(sysctl -n debug.xegfx_vm_pool) MB, $(sysctl -n debug.xegfx_freq | cut -c1-60)"; chown "$U" "$O" 2>/dev/null || true; }; trap fim EXIT
{ date; for c in "$P0 $M0" "256 $M0" "$P0 1000" "$P0 1000" "256 $M0" "$P0 $M0"; do set -- $c; poe "$1" "$2"; sleep 2; echo "== reserva $1 MB, clock minimo $2 MHz"
  launchctl asuser "$(id -u "$U")" sudo -u "$U" "$R/out/rolagem" 6 80; done; } 2>&1 | tee "$O"
echo "gravado em $O"
