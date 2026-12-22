#!/bin/bash
# <wtl> project: xegfx | author: watchthelight </wtl>
# Host tests for the shim. The shim needs the FreeBSD and Linux trees to build, so each test takes the real function
# out of the shim source (a line "// extract: FILE NAME..." in the test), compiles it against small stubs, and runs it.
# Usage: bash shim/tests/run.sh [test name...]    XG_TEST_CC and PYTHON can be set.
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
CC=${XG_TEST_CC:-clang}
PYTHON=${PYTHON:-$(python3 -c 1 >/dev/null 2>&1 && echo python3 || echo python)}
out=${XG_TEST_OUT:-$root/out/shim-tests}
mkdir -p "$out"
fail=0
tests=("$@")
[ ${#tests[@]} -eq 0 ] && tests=($(cd "$here" && ls t_*.c | sed 's/\.c$//'))
for t in "${tests[@]}"; do
	: > "$out/$t.inc"
	while read -r _ _ file names; do
		(cd "$root" && $PYTHON shim/tests/extract.py "$file" $names) >> "$out/$t.inc" || { echo "FAIL $t (extract)"; fail=1; continue 2; }
	done < <(grep '^// extract: ' "$here/$t.c")
	if ! $CC -std=gnu11 -Wall -Wno-unused-function -fsanitize=undefined -fno-sanitize-recover=undefined \
	    -I"$out" -I"$here" -o "$out/$t${EXE:-}" "$here/$t.c"; then
		echo "FAIL $t (compile)"; fail=1; continue
	fi
	if "$out/$t${EXE:-}"; then echo "ok   $t"; else echo "FAIL $t"; fail=1; fi
done
exit $fail
