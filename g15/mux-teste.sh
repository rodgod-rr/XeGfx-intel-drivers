#!/bin/bash
# Teste do painel que sai e volta (boot-arg xegfxmux=1). A TELA APAGA e volta sozinha; tudo e gravado, porque nao da para ver.
#   sudo bash g15/mux-teste.sh 1 [segundos]        solta com a energia do painel e o link desligados (padrao: 20 s)
#   sudo bash g15/mux-teste.sh 2 [segundos]        solta com o link ligado
#   sudo bash g15/mux-teste.sh 1 90 tela           com o painel fora, a tela dorme aos 15 s e e acordada aos 35 s
#   sudo bash g15/mux-teste.sh 1 90 repouso        com o painel fora, o Mac dorme aos 15 s; acorde com uma tecla
#   sudo bash g15/mux-teste.sh 3|4 mover [segundos]  o mesmo que 1|2 e MOVE o mux para a RTX (padrao 20 s, ate 300); so depois de 1 e 2 certos
#   sudo bash g15/mux-teste.sh 3 mover 90 tela|repouso   com o painel na RTX, a tela (ou o Mac) dorme aos 15 s
# Nao escreva em debug.xefb_mux com a tela apagada: pedir 3 ou 4 de novo cancela a volta automatica.
{   # lido inteiro antes de comecar: o arquivo pode ser editado com o teste rodando
export PATH=/usr/bin:/bin:/usr/sbin:/sbin LC_ALL=C
R=$(cd "$(dirname "$0")/.." && pwd); M=${1:-}; T=${2:-20}; D=${3:-}
s() { sysctl -n "$1" 2>/dev/null; }
s debug.xefb_mux_info >/dev/null || { echo "sem debug.xefb_mux_info: falta o pacote novo ou o boot-arg xegfxmux=1"; exit 1; }
case "$M" in
  1|2) case "$T" in ''|*[!0-9]*) echo "segundos: um numero"; exit 1;; esac; [ "$T" -ge 10 ] && [ "$T" -le 300 ] || { echo "segundos: 10 a 300"; exit 1; };;
  3|4) [ "$T" = mover ] || { echo "este move o mux para a RTX: escreva 'mover' no fim"; exit 1; }; T=${D:-20}; D=${4:-}
       case "$T" in *[!0-9]*) echo "segundos: um numero"; exit 1;; esac; [ "$T" -ge 20 ] && [ "$T" -le 300 ] || { echo "segundos com mover: 20 a 300"; exit 1; }
       s debug.xefb_mux_info | grep -q 'points to 1, firmware mode [34],' || { echo "o mux nao foi reconhecido na Intel em modo hibrido: nao movo"; exit 1; };;
  *) sed -n 2,9p "$0"; exit 1;;
esac
case "$D" in "") ;; tela|repouso) [ "$T" -ge 90 ] || { echo "com $D: pelo menos 90 s"; exit 1; };; *) echo "o ultimo e 'tela' ou 'repouso'"; exit 1;; esac
[ "$(id -u)" = 0 ] || { echo "rode com sudo"; exit 1; }
I=$(s debug.xefb_mux_info); case "$I" in "panel here, asked for here"*"handler 1"*) ;; *) echo "nao esta pronto: $I"; exit 1;; esac
O=$R/out/mux/modo$M${D:+-$D}-$(date +%Y%m%d-%H%M%S).txt; mkdir -p "${O%/*}"; exec 3>"$O"
g() { echo "$(date +%T) $*" >&3; sync; }
estado() { g "mux: $(s debug.xefb_mux_info)"; g "tela: $(s debug.xefb_power_info)"
  g "quadros $(s debug.xeaccel_iop_ok) falhas $(s debug.xeaccel_iop_fail) perdidos $(s debug.xeaccel_iop_xe_async_lost) | WindowServer $(pgrep -x WindowServer) | $(sysctl -n kern.boottime)"; }
# O que sai de cada placa para o painel: a captura de tela do macOS mostra o desenho dele, nao o que o painel recebe.
rtx() { sysctl debug.nvrmfb_panel_look=1 >/dev/null 2>&1; }   # 4 leituras em 0,4 s, no log do kernel: "mux panel: picture"
reg() { sysctl -n debug.xefb_reg=$(($1)) 2>/dev/null | sed 's/.*-> //'; }
uhd() { local i v= x q=$(s debug.xeaccel_iop_ok); for i in 1 2 3 4 5 6 7 8; do v="$v $(printf %08x $(($(reg 0x701ac) & 0xffffffff)))"; sleep 0.04; done
  q=$(($(s debug.xeaccel_iop_ok)-q))   # quadros que o macOS entregou enquanto isso
  if [ "$(echo $v | tr ' ' '\n' | sort -u | wc -l)" -gt 1 ]; then x="troca de quadro"; elif [ $q -ge 3 ]; then x="PARADA"; else x="nada novo para mostrar"; fi
  g "UHD $1 s depois: $x, $q entregues |$v | conta $(reg 0x70040) autoatualizacao $(printf %08x $(($(reg 0x60840) & 0xffffffff))) cor $(printf %08x $(($(reg 0x4a480) & 0xffffffff))) plano $(printf %08x $(($(reg 0x70180) & 0xffffffff))) luz $(reg 0xc8258)/$(reg 0xc8254)"; }
g "modo $M, $T s, $(sysctl -n kern.bootargs | tr ' ' '\n' | grep xegfxmux)"; estado; INI=$(date '+%Y-%m-%d %H:%M:%S')
echo "A TELA VAI APAGAR em 10 s e deve voltar sozinha em uns $((T+3)) s. Nao mexa em nada ate la."
[ "$D" = repouso ] && echo "O Mac dorme uns 15 s depois de apagar. Conte ate 60 desde que apagou, aperte uma tecla e espere mais uns 90 s."
[ -n "$D" ] && L=5 || L=2; echo "Se passar de $L minutos apagada: segure o botao de energia e ligue de novo."
sleep 10
sysctl debug.xefb_mux_back="$T" >&3 2>&1; sysctl debug.xefb_mux="$M" >&3 2>&1; t0=$SECONDS; pediu=; p=$SECONDS; fez=; acordou=; v=-9
while :; do   # o contador do kernel para com o Mac dormindo: o tempo dormido sai da conta
  sleep 1; [ $((SECONDS-p)) -gt 5 ] && { g "o Mac ficou $((SECONDS-p)) s parado"; t0=$((t0+SECONDS-p)); }; p=$SECONDS
  [ -n "$D" ] && [ -z "$fez" ] && [ $((SECONDS-t0)) -ge 15 ] && { fez=1; g "$D: dormir"; if [ "$D" = tela ]; then pmset displaysleepnow; else pmset sleepnow; fi >&3 2>&1; }
  [ "$D" = tela ] && [ -z "$acordou" ] && [ $((SECONDS-t0)) -ge 35 ] && { acordou=1; g "tela: acordar"; caffeinate -u -t 5 & }
  I=$(s debug.xefb_mux_info); g "$((SECONDS-t0)) s: ${I%% | told*}"; n=$((SECONDS-t0))
  case "$M$I" in [34]"panel away"*) [ -z "$D" ] && [ $n -ge 2 ] && [ $n -le $((T-4)) ] && [ $((n-v)) -ge 4 ] && { v=$n; rtx; };; esac
  case "$I" in "panel here, asked for here"*) [ $((SECONDS-t0)) -ge 3 ] && break;; esac
  [ $((SECONDS-t0)) -ge $((T+30)) ] && [ -z "$pediu" ] && { pediu=1; g "passou do prazo: pedindo a volta (0)"; sysctl debug.xefb_mux=0 >&3 2>&1; }
  [ $((SECONDS-t0)) -ge $((T+120)) ] && { g "desisti de esperar"; break; }
done
for i in 1 3 5; do uhd $i; sleep 1.5; done; estado; [ -n "$D" ] && { g "repouso: $(s debug.xefb_sleep_info | head -2 | tr '\n' ' ')"; pmset -g log | grep -E '^20.* (Sleep|Wake|DarkWake|Failure)  ' | tail -4 | cut -c1-200 >&3; }; sysctl debug.xefb_mux_back=20 >&3 2>&1
log show --start "$INI" --style compact --predicate 'sender BEGINSWITH "XeGfx"' 2>/dev/null | cut -c12-260 | grep -E 'XeGfxIntelFB|lost|fail' | grep -vE 'hw cursor|sleep (down|up) \(state' | tail -60 >&3
case "$M" in 3|4) L=$(log show --start "$INI" --style compact --predicate 'process == "kernel" AND eventMessage CONTAINS "mux panel: picture"' 2>/dev/null | sed -n 's/^20[^ ]* \([0-9:.]*\).*mux panel: \(picture .*\)/\1 \2/p' | awk '{k=$0; sub(/^[^ ]* /,"",k)} k!=u{print} {u=k}')
  { echo "RTX, o que o painel recebeu (drawn: desenho do macOS; sent: o que saiu; picture 9: o preto da saida):"; echo "$L"; } >&3
  P=$(echo "$L" | sed -n 's/.*picture 9: .* sent \([0-9a-f]*\).*/\1/p' | tail -1)
  D=$(echo "$L" | sed -n 's/.*picture 9: drawn \([0-9a-f]*\) .*/\1/p' | tail -1)   # o mesmo preto sai com outro numero a 60 Hz
  V=$(echo "$L" | grep -v 'picture 9:' | sed -n 's/.*drawn \([0-9a-f]*\) .* sent \([0-9a-f]*\).*/\1 \2/p')
  V=$(echo "$V" | awk -v p="${P:-nada}" -v q="${D:-nada}" 'NF==2{n++; if($2==p || $1==q){b++; if(b==n)c0=b} if(!($1 in a)){a[$1];d++} if(!($2 in c)){c[$2];s++}} END{
    if(!n) {print "RTX: nada lido"; exit}
    S=b?s-1:s; D=b?d-1:d   # sem contar o preto
    if(b==n) r="PRETA"; else if(b && !(b==c0 && b<=4)) r="PRETA EM PARTE"; else if(S>1) r="imagem andando" (b ? ", preta so na chegada" : ""); else if(D>1) r="PARADA"; else r="nada mudou no desenho"
    printf("RTX: %d leituras, %d pretas, %d desenhos e %d imagens diferentes: %s\n", n, b, d, s, r)}')
  echo "$V" | tee /dev/fd/3; grep -q 'UHD .*PARADA' "$O" && echo "UHD: PARADA em $(grep -c 'UHD .*PARADA' "$O") de 3 leituras" || echo "UHD: trocando de quadro";; esac
exec 3>&-; chown -R "${SUDO_USER:-root}" "$R/out/mux"
echo "acabou em $((SECONDS-t0)) s: $(s debug.xefb_mux_info | cut -d'|' -f1)"; echo "gravado em $O"
exit 0
}
