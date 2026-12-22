#!/bin/bash
# Tela cheia (6 voltas) + minimizar/restaurar/ampliar/reduzir (4x) + custo por envio, com as chaves do momento. Sem sudo, ~1,5 min.
# Serve para comparar antes e depois de instalar: mesma cena na tela, sem mexer no Mac.   bash g15/medir/transicoes.sh [rotulo]
R=$(cd "$(dirname "$0")/../.." && pwd); O=$R/out/transicoes-$(date +%H%M%S)${1:+-$1}.txt
[ -x "$R/out/janelas" ] || swiftc -O "$R/g15/medir/janelas.swift" -o "$R/out/janelas" 2>/dev/null
q() { sysctl -n debug.xeaccel_iop_ok; }
{ echo "$(date) | xe-live $(cat /Library/GPUBundles/nvmtl-xe/xe-live 2>/dev/null || echo padrao) | $(uptime | sed 's/.*up/up/')"
  a=$(q); echo "parado: $(bash "$R/g15/medir/envio.sh" 8), $(( ($(q) - a) / 8 )) composicoes/s"
  "$R/out/tela-cheia" nativa 6; "$R/out/janelas" 4
  sysctl debug.xeaccel_iop_xe_async_lost; } 2>&1 | tee "$O"
echo "gravado em $O"
