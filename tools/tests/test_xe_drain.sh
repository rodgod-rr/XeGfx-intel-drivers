#!/bin/bash
# The Intel panel's queue that stays full (xe_drain.h), on a simulated display and window server. The driver without the change ("old") must
# fail, and so must the change with one of its guards taken out: the test is worth nothing if it does not notice.
set -uo pipefail; cd "$(dirname "$0")/../.."; T=$(mktemp -d); trap '/bin/rm -rf "$T"' EXIT
H=kexts/XeGfxAccel/accel/xe_drain.h; C="clang++ -std=c++20 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined"
$C -I kexts/XeGfxAccel/accel -o "$T/t" tools/tests/host/xe_drain_test.cpp || exit 1
"$T/t"; rc=$?
fails() { local n; if n=$("$2" ${3:-} | tail -1); then echo "BAD passes with $1: the test shows nothing"; rc=1; else echo "ok  fails with $1: $n checks"; fi; }
fails "the driver without the change" "$T/t" old
n=0
broken() { n=$((n+1)); one "$n" "$@" > "$T/o$n" 2>&1 & }
one() {   # what is wrong, the line's text, its replacement
    local d="$T/b$1"; shift; rc=0; mkdir -p "$d"; python3 -I -c 'import sys
p,o,a,b=sys.argv[1:]; s=open(p).read(); assert s.count(a)==1,a; open(o,"w").write(s.replace(a,b))' "$H" "$d/xe_drain.h" "$2" "$3" || { rc=1; return; }
    $C -Wno-unused -I "$d" -o "$d/m" tools/tests/host/xe_drain_test.cpp || { rc=1; return; }
    fails "$1" "$d/m" quiet
}
broken "no look at the line and the clock after the GPU" 'return end && end <= now && d.ns() - t0 < (uint64_t)left * 1000;' 'return true;'
broken "the line looked at but not the clock" ' && d.ns() - t0 < (uint64_t)left * 1000;' '; (void)t0;'
broken "the GPU not waited for" 'if (!d.ready(xe_drain_wait(now))) return false;' 'd.ready(0);'
broken "a try at every full queue" 'd.gap = !d.gap || (skipped && !soon) ? XE_DRAIN_GAP' 'd.gap = skipped || !soon || soon ? 1'
broken "the pause kept from one movement to the next" 'd.last = d.gap = 0;' '(void)0;'
broken "half a second of full queue before the first try" 'XE_DRAIN_FULL   12u' 'XE_DRAIN_FULL   30u'
broken "a try at the first full picture" 'd.streak >= XE_DRAIN_FULL' 'd.streak >= 1'
broken "a pause of up to 8 s between tries" 'XE_DRAIN_GAPMAX 4000000000ull' 'XE_DRAIN_GAPMAX 8000000000ull'
broken "every refresh rate allowed" 'frame >= XE_DRAIN_FRAME && ' 'frame > 0 && '
broken "waiting up to the vblank" 'const uint32_t a = left - keep, b = (left - 120) / 8 * 7;' 'const uint32_t a = left, b = left; (void)keep;'
wait; cat "$T"/o*; grep -qE "BAD|error|Assertion" "$T"/o* && rc=1
exit $rc
