#!/bin/bash
# Teste do painel que sai e volta (boot-arg xegfxmux=1). A TELA APAGA e volta sozinha; tudo e gravado, porque nao da para ver.
#   sudo bash g15/mux-teste.sh 1 [segundos]        solta com a energia do painel e o link desligados (padrao: 20 s)
#   sudo bash g15/mux-teste.sh 2 [segundos]        solta com o link ligado
#   sudo bash g15/mux-teste.sh 3|4 mover           o mesmo que 1|2 e MOVE o mux para a RTX por 20 s; so depois de 1 e 2 certos
# Nao escreva em debug.xefb_mux com a tela apagada: pedir 3 ou 4 de novo cancela a volta automatica.
export PATH=/usr/bin:/bin:/usr/sbin:/sbin LC_ALL=C
R=$(cd "$(dirname "$0")/.." && pwd); M=${1:-}; T=${2:-20}
s() { sysctl -n "$1" 2>/dev/null; }
s debug.xefb_mux_info >/dev/null || { echo "sem debug.xefb_mux_info: falta o pacote novo ou o boot-arg xegfxmux=1"; exit 1; }
case "$M" in
  1|2) case "$T" in ''|*[!0-9]*) echo "segundos: um numero"; exit 1;; esac; [ "$T" -ge 10 ] && [ "$T" -le 300 ] || { echo "segundos: 10 a 300"; exit 1; };;
  3|4) [ "$T" = mover ] || { echo "este move o mux para a RTX: escreva 'mover' no fim"; exit 1; }; T=20
       ioreg -l -w0 | grep XeFBMuxSwitch | grep -q 'points to: integrated GPU, firmware mode: \(hybrid\|dynamic\)' || { echo "o mux nao foi reconhecido na Intel em modo hibrido: nao movo"; exit 1; };;
  *) sed -n 2,6p "$0"; exit 1;;
esac
[ "$(id -u)" = 0 ] || { echo "rode com sudo"; exit 1; }
I=$(s debug.xefb_mux_info); case "$I" in "panel here, asked for here"*"handler 1"*) ;; *) echo "nao esta pronto: $I"; exit 1;; esac
O=$R/out/mux/modo$M-$(date +%Y%m%d-%H%M%S).txt; mkdir -p "${O%/*}"; exec 3>"$O"
g() { echo "$(date +%T) $*" >&3; sync; }
estado() { g "mux: $(s debug.xefb_mux_info)"; g "tela: $(s debug.xefb_power_info)"
  g "quadros $(s debug.xeaccel_iop_ok) falhas $(s debug.xeaccel_iop_fail) perdidos $(s debug.xeaccel_iop_xe_async_lost) | WindowServer $(pgrep -x WindowServer) | $(sysctl -n kern.boottime)"; }
g "modo $M, $T s, $(sysctl -n kern.bootargs | tr ' ' '\n' | grep xegfxmux)"; estado; INI=$(date '+%Y-%m-%d %H:%M:%S')
echo "A TELA VAI APAGAR em 10 s e deve voltar sozinha em uns $((T+3)) s. Nao mexa em nada ate la."
echo "Se passar de 2 minutos apagada: segure o botao de energia e ligue de novo."
sleep 10
sysctl debug.xefb_mux_back="$T" >&3 2>&1; sysctl debug.xefb_mux="$M" >&3 2>&1; t0=$SECONDS; pediu=
while :; do
  sleep 1; I=$(s debug.xefb_mux_info); g "$((SECONDS-t0)) s: ${I%% | told*}"
  case "$I" in "panel here, asked for here"*) [ $((SECONDS-t0)) -ge 3 ] && break;; esac
  [ $((SECONDS-t0)) -ge $((T+30)) ] && [ -z "$pediu" ] && { pediu=1; g "passou do prazo: pedindo a volta (0)"; sysctl debug.xefb_mux=0 >&3 2>&1; }
  [ $((SECONDS-t0)) -ge $((T+120)) ] && { g "desisti de esperar"; break; }
done
sleep 5; estado; sysctl debug.xefb_mux_back=20 >&3 2>&1
log show --start "$INI" --style compact --predicate 'sender BEGINSWITH "XeGfx"' 2>/dev/null | cut -c12-260 | grep -vE 'hw cursor' | tail -60 >&3
exec 3>&-; chown -R "${SUDO_USER:-root}" "$R/out/mux"
echo "acabou em $((SECONDS-t0)) s: $(s debug.xefb_mux_info | cut -d'|' -f1)"; echo "gravado em $O"
