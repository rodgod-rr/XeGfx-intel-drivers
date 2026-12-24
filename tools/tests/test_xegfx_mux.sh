#!/bin/bash
# tools/xegfx-mux against a pretended driver: a sysctl that answers from files. Nothing on this machine is asked or changed.
set -u
HERE=$(cd "$(dirname "$0")" && pwd); TOOL=${XEGFX_MUX_TOOL:-$HERE/../xegfx-mux}
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
cat > "$T/sysctl" <<'F'
#!/bin/bash
# state: here, away; stays; scenarios in files: refuses, dark (never lit), returns (comes back at once, error 8), slow (seconds)
D=$(dirname "$0"); r() { cat "$D/$1" 2>/dev/null; }; now=$(date +%s)
back() { echo here > "$D/state"; rm -f "$D/stays" "$D/until"; }
[ "$(r state)" = away ] && [ -f "$D/until" ] && [ "$now" -ge "$(r until)" ] && { back; echo timer >> "$D/log"; }
if [ "$1" = -n ]; then case $2 in
  debug.xefb_mux_info) [ -f "$D/none" ] && exit 1
    e=0; [ -f "$D/returns" ] && [ -f "$D/went" ] && e=8
    if [ "$(r state)" = here ]; then w="here, asked for here"; else w="away, asked for the other GPU$([ -f "$D/stays" ] && echo ' to stay')"; fi
    echo "panel $w, error $e | told 0, handler $([ -f "$D/nohandler" ] && echo 0 || echo 1) | switch X, points to 1, firmware mode $([ -f "$D/nohybrid" ] && echo 1 || echo 3), moved 0";;
  debug.nvrmfb_panel_lit) [ -f "$D/oldnv" ] && exit 1
    if [ "$(r state)" = here ]; then echo 2; elif [ -f "$D/dark" ] || { [ -f "$D/slow" ] && [ "$now" -lt "$(r lights)" ]; }; then echo 0; else echo 1; fi;;
  *) exit 1;; esac; exit 0; fi
echo "$1" >> "$D/log"; [ -f "$D/refuses" ] && exit 1
case $1 in
  debug.xefb_mux_back=*) echo "${1#*=}" > "$D/back";;
  debug.xefb_mux=0) back;;
  debug.xefb_mux=3) if [ "$(r state)" = away ]; then touch "$D/stays"; rm -f "$D/until"; else touch "$D/went"
      [ -f "$D/returns" ] || { echo away > "$D/state"; echo $((now + $(r back))) > "$D/until"; echo $((now + 3)) > "$D/lights"; }; fi;;
  *) exit 1;; esac
F
chmod 755 "$T/sysctl"; bad=0
# run <name> <answers: ok, wrong, none, both> <expected exit> <expected state> <pattern in the output> <flags...> -- <arguments>
run() (
  name=$1 ans=$2 want=$3 st=$4 pat=$5; shift 5; D=$T/$RANDOM$RANDOM; mkdir "$D"; cp "$T/sysctl" "$D/"; echo here > "$D/state"
  while [ "$1" != -- ]; do case $1 in away) echo away > "$D/state"; touch "$D/stays";; unsure) echo away > "$D/state"; echo 9999999999 > "$D/until";; *) touch "$D/$1";; esac; shift; done; shift
  mkfifo "$D/in"; export XEGFX_MUX_SYSCTL=$D/sysctl XEGFX_MUX_SEE=4 SUDO_USER=nobody-$$
  case $ans in file:*) export XEGFX_MUX_ANSWER=$D/answer;; esac
  bash "$TOOL" "$@" < "$D/in" > "$D/out" 2>&1 & pid=$!
  exec 4> "$D/in"
  case $ans in file:*) sleep 2; echo "${ans#file:}" > "$D/answer";; esac
  case $ans in none|file:*) ;; *)
    for i in $(seq 1 60); do n=$(sed -n 's/.*type \([0-9]*\) and.*/\1/p' "$D/out"); [ -n "$n" ] && break; kill -0 $pid 2>/dev/null || break; sleep 0.2; done
    case $ans in ok) echo "$n" >&4;; wrong) echo 5 >&4;; both) echo 5 >&4; echo "$n" >&4;; int) kill -TERM $pid; echo >&4;; esac 2>/dev/null;;
  esac
  wait $pid; got=$?; exec 4>&-; "$D/sysctl" -n debug.xefb_mux_info >/dev/null
  now=$(cat "$D/state")$([ -f "$D/stays" ] && echo " stays")
  if [ $got = "$want" ] && [ "$now" = "$st" ] && grep -qi -- "$pat" "$D/out"; then echo "ok: $name"; else echo "FAIL: $name: exit $got, $now, said: $(tr '\n' '/' < "$D/out")"; fi
)
{
run "moved, seen, stays"                        ok    0  "away stays" "It stays on"          -- nvidia &
run "the app: stay"                              file:stay 0 "away stays" "It stays on"      -- nvidia &
run "the app: back"                              file:back 2 "here"       "No answer"        -- nvidia &
run "the app: nothing useful written"            file:what 2 "here"       "No answer"        -- nvidia &
run "a wrong number first"                      both  0  "away stays" "not that one"         -- nvidia &
run "only a wrong number: comes back"           wrong 2  "here"       "No answer"            -- nvidia &
run "nobody answers: comes back"                none  2  "here"       "No answer"            -- nvidia &
run "lit a little late"                         ok    0  "away stays" "It stays on"          slow -- nvidia &
run "interrupted while it asks: comes back"     int   1  "here"       "type"                 -- nvidia &
run "the driver brings it back at once"         none  1  "here"       "could not light"      returns -- nvidia &
run "never lit: brought back"                   none  1  "here"       "nothing lit"          dark -- nvidia &
run "there already"                             none  0  "away stays" "already"              away -- nvidia &
run "a change not confirmed yet"                none  1  "away"       "going on"             unsure -- nvidia &
run "the driver refuses"                        none  1  "here"       "refused"              refuses -- nvidia &
run "a NullMoth that cannot tell"               none  1  "here"       "does not wait"        oldnv -- nvidia &
run "macOS not ready"                           none  1  "here"       "try again"            nohandler -- nvidia &
run "not in hybrid mode"                        none  1  "here"       "hybrid"               nohybrid -- nvidia &
run "brought back"                              none  0  "here"       "is on the Intel"      away -- intel &
run "brought back before it was confirmed"      none  0  "here"       "is on the Intel"      unsure -- intel &
run "here already"                              none  0  "here"       "already"              -- intel &
run "status here"                               none  0  "here"       "on the Intel"         -- status &
run "status there"                              none  0  "away stays" "stays there"          away -- status &
run "no mux support"                            none  1  "here"       "xegfxmux=1"           none -- status &
run "no argument"                               none  64 "here"       "usage"                -- &
wait
} > "$T/results"
sort "$T/results"; [ "$(grep -c '^ok' "$T/results")" = 24 ] && ! grep -q '^FAIL' "$T/results" && echo "all ok" || { echo "FAIL"; bad=1; }
exit $bad
