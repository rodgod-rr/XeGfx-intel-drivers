#!/bin/bash
# Servico do boot com o XeGfx, pelo SSD ou pendrive (boot-arg xegfxboot=1, -g15xegfx ou -xegfxteste). Sem esses boot-args sai logo, sem fazer nada.
# xegfxboot=1 basta: e ele que faz o nucleo contar a partida, e uma contada que ninguem confirma desliga o driver nas seguintes (issue 34).
# Guarda os logs em /Library/XeGfx-G15/logs e, no boot nativo, confirma o boot quando ha quadros na tela por 3 min.
# Nunca reinicia a maquina: para voltar ao normal, use uma EFI sem o XeGfx.
# Com /Library/XeGfx-G15/sem-sonda (modo medida) a guarda sai logo depois do CONFIRMADO.
export PATH=/usr/bin:/bin:/usr/sbin:/sbin
BA=" $(sysctl -n kern.bootargs) "
XE=; case "$BA" in *" xegfxboot=1 "*|*" -g15xegfx "*|*" -xegfxteste "*) XE=1;; esac

# GC6 of the NVIDIA GPU (boot argument nvrmgc6). The NVRM kext counts each start with it in the NVRAM variable nvrm-gc6-starts, and comes up
# without it when it finds a start nobody confirmed. Here a start is confirmed, always with the desktop up: once the GPU went in and came
# back; after 3 minutes when RM refuses GC6; and when the Mac is shut down or restarted in order, because a Mac that hung does not get that
# far. A GPU that has not gone in yet, or sleeps and has not come back once, proves nothing: the way back is where a Mac hangs. The start waits.
# A start that was held off says nothing about GC6: its count stays until the person clears it, or a machine that hangs would hang at every
# second start. A system sleep that hangs after the confirmation is not seen. NVRAM is written only while the count is not zero.
GC6=; case "$BA" in *" nvrmgc6=1 "*|*" nvrmgc6=2 "*) GC6=1;; esac
gc6_status() { ioreg -r -k NVRMGC6Status -d1 -w0 2>/dev/null | sed -n 's/.*"NVRMGC6Status" = {\(.*\)}.*/\1/p' | head -1; }
gc6_value() { printf '%s\n' "$1" | sed -n "s/.*\"$2\"=\"\{0,1\}\([A-Za-z0-9]*\).*/\1/p"; }
gc6_count() { nvram nvrm-gc6-starts 2>/dev/null | awk -F'\t' '{print $2}'; }
# $1 = the status, $2 = seconds with the same WindowServer. Answers yes, wait, held or none.
gc6_decide() {
  [ -n "$1" ] || { if [ "$2" -ge 180 ]; then echo none; else echo wait; fi; return; }
  [ "$(gc6_value "$1" HeldOff)" != Yes ] || { echo held; return; }
  [ "$(gc6_value "$1" State)" != lost ] || { echo wait; return; }
  local out; out=$(gc6_value "$1" Exits)
  if [ "${out:-0}" -ge 1 ] && [ "$2" -ge 60 ]; then echo yes
  elif [ "$2" -ge 180 ] && [ "$(gc6_value "$1" State)" = off ]; then echo yes
  else echo wait; fi
}
gc6_ws=; gc6_since=0   # WindowServer, and since when
gc6_yes() { GC6=; case "$(gc6_count)" in ''|%00) diz "GC6: nada a confirmar";;
  *) nvram nvrm-gc6-starts=%00 2>/dev/null; nvram -s 2>/dev/null; diz "GC6 CONFIRMADO, $1 ($(gc6_count)): $2";; esac; }
# One look. Clears GC6 when there is nothing left to do in this start.
gc6_look() {
  [ -n "$GC6" ] || return 0
  local st ws; st=$(gc6_status); ws=$(pgrep -x WindowServer | head -1)
  [ -n "$ws" ] && [ "$ws" = "$gc6_ws" ] || gc6_since=$SECONDS; gc6_ws=$ws
  case $(gc6_decide "$st" $((SECONDS - gc6_since))) in
    held) diz "GC6: esta partida veio sem ele, pela protecao; a contagem fica"; GC6=;;
    none) diz "GC6: o driver da NVIDIA nao responde por ele; a contagem fica"; GC6=;;
    yes) gc6_yes "de pe" "$st";;
  esac
}
# SIGTERM: the Mac shuts down or restarts in order, with the desktop up for 10 s by then and the GPU not lost.
gc6_bye() {
  [ -n "$GC6" ] && [ -n "$gc6_ws" ] && [ $((SECONDS - gc6_since)) -ge 10 ] || return 0
  local st; st=$(gc6_status); [ -n "$st" ] || return 0
  case "$(gc6_value "$st" HeldOff) $(gc6_value "$st" State)" in Yes*|*" lost") ;; *) gc6_yes "desligamento em ordem" "$st";; esac
}
# The same for XeGfx's own counts: a Mac restarted in order, that drew its desktop in two looks (some 10 s) with the GPU well, did start. Without
# this a quick restart counted as a failed start, and the next one came up without Metal (issues 17 and 26). It was six looks: a restart 15 s after
# the desktop was not confirmed on the G15 (26/12), and a Mac that hung does not shut down in order. The desktop may go a moment before SIGTERM.
# The display has a count of its own, which its kext clears after 120 s: two quick restarts left it at 2, and the third start had no display driver.
xe_good=
xe_bye() {
  [ -n "$xe_good" ] && [ $((SECONDS - xe_good)) -le 60 ] || { diz "desligamento em ordem, mas sem a area de trabalho por tempo bastante: a contagem fica como estava"; return 0; }
  local v z= r=
  for v in xegfx-boot-starts xeintelfb-starts; do
    case "$(nvram "$v" 2>/dev/null | awk -F'\t' '{print $2}')" in ''|%00) ;; *) nvram "$v=%00" 2>/dev/null
      case "$(nvram "$v" 2>/dev/null | awk -F'\t' '{print $2}')" in ''|%00) z="$z $v";; *) r="$r $v";; esac;; esac; done
  [ -z "$r" ] || diz "NAO CONFIRMADO, desligamento em ordem: a NVRAM nao aceitou a escrita:$r"
  [ -z "$z" ] || { nvram -s 2>/dev/null; diz "CONFIRMADO, desligamento em ordem com a area de trabalho no XeGfx:$z"; }
}
# $1 = the count read back: a write that NVRAM refused must not pass for a confirmation.
xe_said() { case "$1" in ''|%00) echo "CONFIRMADO: area de trabalho no XeGfx por 3 min (xegfx-boot-starts=$1)";;
  *) echo "NAO CONFIRMADO: a NVRAM nao aceitou a escrita (xegfx-boot-starts=$1); a proxima partida vem sem o XeGfx";; esac; }
# A hang that the GPU came back from is not a failed start: a damaged video is enough for one, and the next start came up without Metal (30/12). It
# starts the three minutes again, and the GPU must draw 60 frames more (xe_q: how many it had) before the start counts as good. One that is gone
# draws none. The log keeps the old lines and drops the oldest, so both their number and the last one are compared with those of the look before.
xe_q=0; xe_n=0; xe_last=; xe_hung=
xe_trouble() {   # $1 = the log, $2 = the frames so far. True when there is something new
  local n last; last=$(grep -aiE 'GPU HANG|wedged|resetting' "$1" 2>/dev/null); n=0; [ -z "$last" ] || n=$(printf '%s\n' "$last" | wc -l | tr -d ' '); last=${last##*$'\n'}
  set -- "$2" "$xe_n" "$xe_last"; xe_n=$n; xe_last=$last
  [ "$n" -gt 0 ] && { [ "$n" -gt "$2" ] || [ "$last" != "$3" ]; } || return 1
  xe_hung=1; xe_q=${1:-0}
}
nap() { sleep "$1" & wait $!; }   # a plain sleep would hold the trap back until it ends
# What is left when the rest of this script is done: a look every 5 s, and every minute after the first 5 (WindowServer may have started again).
gc6_rest() { while [ -n "$GC6" ]; do gc6_look; [ -n "$GC6" ] || break; if [ $SECONDS -lt 300 ]; then nap 5; else nap 60; fi; done; }

# The flight recorder (boot-arg xegfxbox, off otherwise; shim/include/xg_box.h, tools/xgbox.c): for a Mac that freezes and leaves no report
# (issue 23). Its program writes box-1.txt and box-2.txt here every second, and the logs below are then kept for as long as the Mac is on. It is
# told to end before this script does: with xegfxbox=2 the kernel takes a recorder that stays silent for a frozen Mac.
BOX=; [ -z "$XE" ] || case "$BA" in *" xegfxbox=1 "*|*" xegfxbox=2 "*) BOX=1;; esac
boxp=; boxn=0
box_on() { [ -n "$BOX" ] && [ $boxn -lt 5 ] && { [ -z "$boxp" ] || ! kill -0 "$boxp" 2>/dev/null; } || return 0
  [ -z "$boxp" ] || diz "o gravador saiu; comecando outro"; /Library/XeGfx-G15/xgbox "$D" 2>> "$D/guarda.log" & boxp=$!; boxn=$((boxn+1)); }
box_bye() { [ -z "$boxp" ] || { kill -TERM "$boxp"; wait "$boxp"; } 2>/dev/null; }

[ -n "$XE$GC6" ] || exit 0
D=/Library/XeGfx-G15/logs/$(date +%Y%m%d-%H%M%S); mkdir -p "$D"
diz() { echo "$(date '+%T') $*" >> "$D/guarda.log"; }
diz "boot-args:$BA"; diz "guardas: $(nvram -p | grep -E 'xegfx|nullmoth-nv|nvrm-gc6' | tr '\t\n' '= ')"
trap 'xe_bye; gc6_bye; box_bye; exit 0' TERM
[ -n "$XE" ] || { gc6_rest; chmod -R a+rX /Library/XeGfx-G15/logs; exit 0; }
# a guarda de boot da NVIDIA contaria as quedas do WindowServer daqui contra a RTX e a desligaria no boot normal
launchctl bootout system/com.nullmoth.bootguard 2>/dev/null
kmutil showloaded 2>/dev/null | grep -vE 'com\.apple\.(iokit|driver|kpi|kec|filesystems)' > "$D/kexts.txt"
s() { sysctl -n "$1" 2>/dev/null; }
bons=0; ws0=; case "$BA" in *" xegfxboot=1 "*) NAT=1;; *) NAT=;; esac
i=0; while i=$((i+1)); [ "$i" -le 720 ] || [ -n "$BOX" ]; do box_on
  ws=$(pgrep -x WindowServer | head -1); q=$(s debug.xeaccel_iop_ok)
  sysctl -b debug.xegfx_log > "$D/xegfx.log.n" 2>/dev/null && mv -f "$D/xegfx.log.n" "$D/xegfx.log"
  ruim=; xe_trouble "$D/xegfx.log" "$q" && ruim=1
  diz "estagio=$(s debug.xegfx_stage) quadros=$q falhas=$(s debug.xeaccel_iop_fail) windowserver=$ws hang=$xe_n"
  [ -z "$ruim" ] || diz "a GPU travou; se voltou, os 3 minutos recomecam: $xe_last"
  dmesg > "$D/dmesg.n" 2>/dev/null && mv -f "$D/dmesg.n" "$D/dmesg.txt"
  if [ -n "$NAT" ]; then
    if [ -n "$ws" ] && [ "$ws" = "$ws0" ] && [ $((${q:-0} - xe_q)) -ge 60 ] && [ -z "$ruim" ]; then bons=$((bons+1)); else bons=0; fi
    # after a hang two looks are not enough: a restart in order counts only once the three minutes went by
    [ "$bons" -lt 2 ] || { [ -n "$xe_hung" ] && [ "$bons" -lt 36 ]; } || xe_good=$SECONDS; [ -z "$ruim" ] || xe_good=
    # zero e -s, nunca -d: apagar nao chega a NVRAM sem um desligamento limpo (N-283), e depois de um corte seco o boot seguinte subiria sem Metal
    [ "$bons" = 36 ] && { nvram xegfx-boot-starts=%00 2>/dev/null; nvram -s 2>/dev/null; diz "$(xe_said "$(nvram xegfx-boot-starts 2>/dev/null | awk -F'\t' '{print $2}')")"
      # modo medida: sem as sondas a cada 5 s (dmesg, logs, sync) depois de confirmar o boot
      [ -z "$BOX" ] && [ -f /Library/XeGfx-G15/sem-sonda ] && { diz "sem-sonda: a guarda sai depois da confirmacao"; gc6_rest; chmod -R a+rX /Library/XeGfx-G15/logs; exit 0; }; }
  fi
  ws0=$ws; [ $((i % 6)) = 0 ] && { cp /private/tmp/nvmtl*.log "$D/" 2>/dev/null
    ioreg -r -c XeGfxBoot -d1 > "$D/boot-nativo.txt" 2>/dev/null; ioreg -r -c XeGfxResident -d1 -w0 > "$D/residente.txt" 2>/dev/null; }
  gc6_look; chmod -R a+rX /Library/XeGfx-G15/logs; sync; nap 5
done
gc6_rest
