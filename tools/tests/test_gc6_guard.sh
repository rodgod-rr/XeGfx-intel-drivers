#!/bin/bash
# g15/guarda.sh (the start guards of GC6 and of XeGfx), run whole, in pretended time and with a pretended NVRM and NVRAM. Nothing on this machine is asked or changed.
# All of it at once is some 1000 processes a second, and the screen stutters. ONLY=<part of a name>: just those cases, one after the other. GUARD=<file>: another guard.
set -u
R=$(cd "$(dirname "$0")/../.." && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; mkdir "$T/bin"; N=0
stub() { printf '#!/bin/bash\nnow=$(<"$W/now")\n%s\n' "$2" > "$T/bin/$1"; chmod 755 "$T/bin/$1"; }   # W: the folder of one case
stub sysctl 'case "$2" in kern.bootargs) cat "$W/args";; debug.xeaccel_iop_ok) [ ! -f "$W/still" ] || [ "$now" -lt "$(<"$W/still")" ] || now=$(<"$W/still"); echo $((900 + now * 30));; debug.xegfx_log) [ ! -f "$W/hang" ] || for h in $(<"$W/hang"); do [ "$now" -lt "$h" ] || echo "GPU HANG: in xnu [$h]"; done | if [ -f "$W/drop" ] && [ "$now" -ge "$(<"$W/drop")" ]; then tail -1; else cat; fi;; esac'
stub pgrep '[ ! -f "$W/gone" ] || [ "$now" -lt "$(cat "$W/gone")" ] || exit 1; [ -f "$W/restless" ] && echo "$now" || { [ "$now" -ge 10 ] && echo 77; }'   # WindowServer appears at 10 s; restless: another one at each look
stub nvram 'case "$1" in xeintelfb-starts=*) echo "$now" >> "$W/pwrites"; echo "${1#*=}" > "$W/pcount";; xeintelfb-starts) [ -f "$W/pcount" ] && printf "xeintelfb-starts\t%s\n" "$(<"$W/pcount")";; xegfx-boot-starts=*) echo "$now" >> "$W/xwrites"; [ -f "$W/readonly" ] || echo "${1#*=}" > "$W/xcount";; xegfx-boot-starts) [ -f "$W/xcount" ] && printf "xegfx-boot-starts\t%s\n" "$(<"$W/xcount")";; nvrm-gc6-starts=*) echo "$now" >> "$W/writes"; echo "${1#*=}" > "$W/count";; nvrm-gc6-starts) [ -f "$W/count" ] && printf "nvrm-gc6-starts\t%s\n" "$(<"$W/count")";; esac'
# the status file has lines "<from second> <the dictionary>"; the last one that applies is shown as ioreg shows it
stub ioreg 'case "$*" in *NVRMGC6Status*) awk -v n="$now" "\$1<=n{l=\$0} END{sub(/^[0-9]+ /,\"\",l); if (l!=\"\") print \"      \\\"NVRMGC6Status\\\" = {\" l \"}\"}" "$W/status";; esac'
for c in kmutil dmesg launchctl sync; do stub $c :; done
# only its folder and its clock are replaced: a sleep moves the time on, and at the second in "end" the Mac is gone
sed -e "s#^export PATH=.*#export PATH=$T/bin:/usr/bin:/bin:/usr/sbin:/sbin; tick() { SECONDS=\$((SECONDS + \$1)); echo \$SECONDS > \$W/now; if [ -f \$W/term ] \&\& [ \$SECONDS -ge \$(<\$W/term) ]; then rm \$W/term; kill -TERM \$\$; fi; [ \$SECONDS -lt \$(<\$W/end) ] || kill -9 \$\$; }#" \
    -e "s#/Library/XeGfx-G15#\$W/lib#g" -e 's/-le 720 /-le 60 /' -e 's/^nap() .*/nap() { tick "$1"; }/' "${GUARD:-$R/g15/guarda.sh}" > "$T/guarda.sh"
grep -q '^nap() { tick' "$T/guarda.sh" && ! grep -q '^[^#]*sleep' "$T/guarda.sh" || { echo "the clock was not replaced"; exit 1; }
st() { echo "$1 \"Wanted\"=Yes,\"State\"=\"$2\",\"Cut\"=\"yes\",\"CutWhy\"=\"\",\"CutNow\"=No,\"Entries\"=$3,\"Exits\"=$4,\"Failures\"=0,\"Cuts\"=$3,\"CutBusy\"=0,\"BackMs\"=1200,\"HeldOff\"=${5:-No},\"Why\"=\"\""; }
# one <name> <when it was confirmed: a-b seconds, or never> <boot args> <count before> <end> <flags...>
one() { local name=$1 want=$2 args=$3 got ok=; echo 0 > "$W/now"; echo "$3" > "$W/args"; [ "$4" = none ] || echo "$4" > "$W/count"; echo "$5" > "$W/end"; mkdir "$W/lib"
  shift 5; while [ $# -gt 0 ]; do case $1 in probe) touch "$W/lib/sem-sonda";; term=*) echo "${1#term=}" > "$W/term";; gone=*) echo "${1#gone=}" > "$W/gone";; *) touch "$W/$1";; esac; shift; done
  { bash "$T/guarda.sh" > "$W/out" 2>&1; } 2>/dev/null; got=$(cat "$W/writes" 2>/dev/null | tr '\n' ' ')
  case $want in never|nothing) [ -z "$got" ] && ok=1;; *) [ "$(echo $got | wc -w)" -eq 1 ] && [ $got -ge "${want%-*}" ] && [ $got -le "${want#*-}" ] && [ "$(<"$W/count")" = %00 ] && ok=1;; esac
  [ "$want" = nothing ] && [ -e "$W/lib/logs" ] && ok=
  if [ -n "$ok" ] && [ ! -s "$W/out" ]; then echo "ok: [$args] $name"; else echo "BAD: [$args] $name: written at '$got', expected $want; $(head -3 "$W/out")"; fi; }
# a case that ONLY leaves out is not counted; with it, each case ends before the next
skip() { [[ "$1" != *"${ONLY:-}"* ]]; }
t() { ! skip "$1" || return 0; N=$((N + 1)); export W=$T/$(printf %03d $N); mkdir "$W"; cat > "$W/status"; one "$@" > "$W/said" 2>&1 & [ -z "${ONLY:-}" ] || wait; }   # the status comes on stdin
awake() { st 0 active 0 0; }; asleep() { awake; st 100 gc6 1 0; }; cycle() { asleep; st 130 active 1 1; }; lost() { awake; st 40 lost 2 1; }; held() { st 0 off 0 0 Yes; }
for a in "nvrmgc6=1" "-xegfxteste xegfxboot=1 nvrmgc6=1" "nvrmgc6=2"; do
  t "in and back once" 130-140 "$a" %01 1500 < <(cycle)
  t "never goes in: it says nothing" never "$a" %01 1500 < <(awake)
  t "goes in late" 900-965 "$a" %01 1500 < <(awake; st 700 gc6 1 0; st 900 active 1 1)
  t "hangs when it goes in late" never "$a" %01 690 < <(awake; st 700 gc6 1 0)
  t "never went in, shut down in order" 600-660 "$a" %01 1500 term=600 < <(awake)
  t "restarted in order a minute after the desktop" 70-80 "$a" %01 1500 term=70 < <(asleep)
  t "restarted in order before the desktop is there" never "$a" %01 1500 term=15 < <(awake)
  t "restarted in order 15 s after WindowServer" 25-32 "$a" %01 1500 term=25 < <(awake)
  t "shut down in order with the desktop gone" never "$a" %01 1500 gone=400 term=470 < <(awake)
  t "shut down in order with the GPU lost" never "$a" %01 1500 term=600 < <(lost)
  t "shut down in order, held off" never "$a" %01 1500 term=600 < <(held)
  t "shut down in order, confirmed already" 130-140 "$a" %01 1500 term=600 < <(cycle)
  t "asleep, and not back yet: it says nothing" never "$a" %01 1500 < <(asleep)
  t "asleep for long, and shut down in order" 900-965 "$a" %01 1500 term=900 < <(asleep)
  t "hangs on the first way back, after a long sleep" never "$a" %01 1195 < <(asleep; st 1200 active 1 1)
  t "shut down while asleep, a minute after it went in" never "$a" %01 165 < <(asleep)
  t "lost on the first way back, after a long sleep" never "$a" %01 1500 < <(asleep; st 1200 lost 1 0)
  t "back while the desktop is still coming up" 70-80 "$a" %01 900 < <(st 0 active 2 2)
  t "held off: the count stays" never "$a" %01 900 < <(held)
  t "the GPU did not come back" never "$a" %01 900 < <(lost)
  t "confirmed already: nothing written" never "$a" %00 900 < <(cycle)
  t "no count: nothing written" never "$a" none 900 < <(cycle)
  t "a driver without GC6" never "$a" %01 900 < /dev/null
  t "WindowServer keeps dying" never "$a" %01 900 restless < <(cycle)
  t "restarted two minutes after the desktop" never "$a" %01 130 < <(awake)
  t "GC6 refused by RM" 185-200 "$a" %01 900 < <(st 0 off 0 0)
done
t "with the probes off once XeGfx is confirmed" 1200-1265 "-xegfxteste xegfxboot=1 nvrmgc6=1" %01 1500 probe < <(asleep; st 1200 active 1 1)
for a in "keepsyms=1" "nvrmgc6=0" "xnvrmgc6=1" "nvrmgc6=10"; do t "without the argument: nothing at all" nothing "$a" %01 900 < <(cycle); done
t "XeGfx without GC6: the count is not touched" never "-xegfxteste xegfxboot=1" %01 900 < <(cycle)
# XeGfx's own count. x <name> <when, or never> <count before> <end> <flags...>
xone() { local name=$1 want=$2 got ok=; echo 0 > "$W/now"; echo "${ARGS:--xegfxteste xegfxboot=1}" > "$W/args"; echo "$3" > "$W/xcount"; echo "$4" > "$W/end"; mkdir "$W/lib"; : > "$W/status"
  shift 4; while [ $# -gt 0 ]; do case $1 in probe) touch "$W/lib/sem-sonda";; *=*) echo "${1#*=}" > "$W/${1%%=*}";; *) touch "$W/$1";; esac; shift; done
  { bash "$T/guarda.sh" > "$W/out" 2>&1; } 2>/dev/null; got=$(cat "$W/xwrites" 2>/dev/null | tr '\n' ' ')
  if [ "$want" = never ]; then [ -z "$got" ] && ok=1; else [ "$(echo $got | wc -w)" -eq 1 ] && [ $got -ge "${want%-*}" ] && [ $got -le "${want#*-}" ] && { [ -f "$W/readonly" ] || [ "$(<"$W/xcount")" = %00 ]; } && ok=1; fi
  [ ! -f "$W/says" ] || cat "$W"/lib/logs/*/guarda.log | grep -E '[0-9] (NAO )?CONFIRMADO' | grep -q "^[^ ]* $(<"$W/says")" || { ok=; got="$got, the log says $(cat "$W"/lib/logs/*/guarda.log | grep CONFIRMADO)"; }
  [ ! -f "$W/panel" ] || [ "$(<"$W/panel")" = "$(<"$W/pcount") $(cat "$W/pwrites" 2>/dev/null | wc -l | tr -d ' ')" ] || { ok=; got="$got, the display's count $(<"$W/pcount")"; }
  if [ -n "$ok" ] && [ ! -s "$W/out" ]; then echo "ok: [XeGfx] $name"; else echo "BAD: [XeGfx] $name: written at '$got', expected $want; $(head -3 "$W/out")"; fi; }
x() { ! skip "$1" || return 0; N=$((N + 1)); export W=$T/$(printf %03d $N); mkdir "$W"; xone "$@" > "$W/said" 2>&1 & [ -z "${ONLY:-}" ] || wait; }
x "three minutes of desktop" 190-215 %01 250
x "restarted in order a minute after the start" 60-70 %01 250 term=60
x "restarted in order after one look at the desktop" never %01 250 term=17
x "restarted in order 15 s after the desktop, as on the G15" 25-32 %01 250 term=25
x "the desktop goes just before the restart" 65-75 %01 250 gone=60 term=68
x "the desktop gone for more than a minute" never %01 250 gone=60 term=140
x "hangs, or loses power, after a minute" never %01 65
x "the GPU hung, then restarted in order" never %01 250 hang=70 term=80
x "the GPU hung before the desktop was up for long" never %01 250 hang=20 term=100
# a hang that passed (a damaged video, 30/12) starts the three minutes again, and the GPU must draw after it; one that is gone never does
x "the GPU hung and came back" 250-275 %01 300 hang=70
x "the GPU hung twice and came back" 240-265 %01 300 "hang=20 60"
x "the GPU hung twice, and the log drops the first" 240-265 %01 300 "hang=20 60" drop=100
x "the GPU hung and draws no more" never %01 300 hang=70 still=70
x "the GPU hung and draws no more, restarted in order" never %01 300 hang=70 still=70 term=280
x "the GPU hung again and again" never %01 300 "hang=40 100 160 220 280"
x "the GPU hung after the start was confirmed" 190-215 %01 300 hang=225
x "WindowServer keeps dying, restarted in order" never %01 250 restless term=100
x "confirmed already, then restarted" never %00 100 term=60
x "with the probes off" 190-215 %01 250 probe
x "the log says it was confirmed" 190-215 %01 250 "says=CONFIRMADO"
x "NVRAM refuses the write: the log says so" 190-215 %01 250 readonly "says=NAO CONFIRMADO"
x "NVRAM refuses it at a quick restart" 60-70 %01 250 term=60 readonly "says=NAO CONFIRMADO"
# an EFI made by hand from the README has xegfxboot=1 and no -xegfxteste (issue 34): the driver starts and is counted, so the start is confirmed too
ARGS="amfi=0x80 xegfxboot=1" x "xegfxboot=1 alone, three minutes of desktop" 190-215 %01 250
ARGS="amfi=0x80 xegfxboot=1" x "xegfxboot=1 alone, the retry was in use" 190-215 %81 250
ARGS="amfi=0x80 xegfxboot=1" x "xegfxboot=1 alone, restarted in order" 60-70 %01 250 term=60
ARGS="xegfxboot=1" x "xegfxboot=1 alone, hangs after a minute" never %01 65
ARGS="xegfxboot=0" x "xegfxboot=0: not a start of ours" never %01 250
# the display has its own count (xeintelfb-starts), which its kext clears after 120 s: "panel" is what it must be at the end, and how often it was written
x "display: a quick restart clears both" 60-70 %01 250 term=60 pcount=%01 "panel=%00 1"
x "display: also when the other one is clear" never %00 250 term=60 pcount=%01 "panel=%00 1"
x "display: the retry it had used too" 60-70 %01 250 term=60 pcount=%81 "panel=%00 1"
x "display: clear already" 60-70 %01 250 term=60 pcount=%00 "panel=%00 0"
x "display: after one look at the desktop it stays" never %01 250 term=17 pcount=%01 "panel=%01 0"
x "display: 15 s after the desktop" 25-32 %01 250 term=25 pcount=%01 "panel=%00 1"
x "display: it stays when the Mac hangs" never %01 65 pcount=%01 "panel=%01 0"
x "display: it stays when the GPU hung" never %01 250 hang=70 term=80 pcount=%01 "panel=%01 0"
# the flight recorder (xegfxbox): "box" is what its program must have said, "rounds" the fewest looks the guard must have had (60 is its hour here)
bx() { ! skip "$1" || return 0; N=$((N + 1)); export W=$T/$(printf %03d $N); mkdir "$W" "$W/lib"; printf '#!/bin/bash\necho "on $(ls -d "$1" | grep -c /logs/)" >> "$W/boxsaid"; [ ! -f "$W/always" ] || exit 1; [ ! -f "$W/dies" ] || { rm "$W/dies"; exit 1; }\ntrap "echo bye >> $W/boxsaid; exit 0" TERM; while kill -0 $PPID 2>/dev/null; do sleep 0.2; done\n' > "$W/lib/xgbox"; chmod 755 "$W/lib/xgbox"
  bxone "$@" > "$W/said" 2>&1 & [ -z "${ONLY:-}" ] || wait; }
bxone() { local name=$1 box=$2 rounds=$3 got n; echo 0 > "$W/now"; echo "$4" > "$W/args"; echo %01 > "$W/xcount"; echo "$5" > "$W/end"; : > "$W/status"; shift 5
  while [ $# -gt 0 ]; do case $1 in probe) touch "$W/lib/sem-sonda";; *=*) echo "${1#*=}" > "$W/${1%%=*}";; *) touch "$W/$1";; esac; shift; done
  { bash "$T/guarda.sh" > "$W/out" 2>&1; } 2>/dev/null; got=$(cat "$W/boxsaid" 2>/dev/null | tr '\n' ' '); n=$(cat "$W"/lib/logs/*/guarda.log 2>/dev/null | grep -c estagio=)
  if [ "$got" = "$box" ] && [ "$n" -ge "$rounds" ] && { [ "$rounds" -gt 60 ] || [ "$n" -le 60 ]; } && [ ! -s "$W/out" ]; then echo "ok: [box] $name"; else echo "BAD: [box] $name: '$got' in $n looks, expected '$box' in $rounds; $(head -3 "$W/out")"; fi; }
bx "the recorder runs, and ends when the Mac is restarted" "on 1 bye " 5 "xegfxboot=1 xegfxbox=2" 300 term=60
bx "the recorder: the guard goes on after its hour" "on 1 bye " 75 "xegfxboot=1 xegfxbox=1" 900 term=400
bx "the recorder: also with the probes off" "on 1 bye " 75 "xegfxboot=1 xegfxbox=2" 900 term=400 probe
bx "the recorder that died is started again" "on 1 on 1 bye " 5 "xegfxboot=1 xegfxbox=2" 300 term=60 dies
bx "the recorder that always dies is given up" "on 1 on 1 on 1 on 1 on 1 " 75 "xegfxboot=1 xegfxbox=2" 900 term=400 always
bx "no recorder without the argument" "" 50 "xegfxboot=1" 900 term=400
bx "no recorder with xegfxbox=0" "" 50 "xegfxboot=1 xegfxbox=0" 900 term=400
bx "no recorder without XeGfx" "" 0 "xegfxbox=2 nvrmgc6=1" 100 term=60
# in real time: a shutdown does not wait for the pause between two looks
real() { export W=$T/real; mkdir "$W"; awake > "$W/status"; echo 30 > "$W/now"; echo "nvrmgc6=1" > "$W/args"; echo %01 > "$W/count"; mkdir "$W/lib"
  sed -e "s#^export PATH=.*#export PATH=$T/bin:/usr/bin:/bin:/usr/sbin:/sbin#" -e "s#/Library/XeGfx-G15#$W/lib#g" "${GUARD:-$R/g15/guarda.sh}" > "$W/guarda.sh"
  bash "$W/guarda.sh" > "$W/out" 2>&1 & local p=$! i; for i in $(seq 50); do [ -s "$W"/lib/logs/*/guarda.log ] && break; sleep 0.1; done; sleep 0.7; kill -TERM $p
  for i in $(seq 20); do kill -0 $p 2>/dev/null || { echo "ok: ends at once when the Mac shuts down"; return; }; sleep 0.1; done; echo "BAD: still there 2 s after SIGTERM"; kill -9 $p; }
skip "real time" || { N=$((N + 1)); mkdir "$T/0real"; }; skip "real time" || real > "$T/0real/said" 2>/dev/null &
wait; cat "$T"/[0-9]*/said; n=$(cat "$T"/[0-9]*/said | grep -c '^ok'); [ "$n" = "$N" ] && echo "all ok ($n)"; [ "$n" = "$N" ]
