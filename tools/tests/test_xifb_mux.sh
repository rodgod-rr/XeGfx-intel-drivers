#!/bin/bash
# The panel's way to the other GPU and back (kexts/XeGfxIntelFB/xifb_mux.h) against a model. No kernel, no display.
set -u
HERE=$(cd "$(dirname "$0")" && pwd); SRC=${XIFB_MUX_DIR:-$HERE/../../kexts/XeGfxIntelFB}
T=$(mktemp -d); trap 'rm -f "$T"/t; rmdir "$T"' EXIT
"${CXX:-clang++}" -std=c++17 -Wall -Wextra -Wno-unused-parameter -I"$SRC" "$HERE/host/xifb_mux_test.cpp" -o "$T/t" || { echo "FAIL: build"; exit 1; }
"$T/t"
