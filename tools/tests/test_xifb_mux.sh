#!/bin/bash
# The panel's way to the other GPU and back (kexts/XeGfxIntelFB/xifb_mux.h) against a model, and the search for the mux in
# ACPI (xifb_mux_acpi.h) against small trees. No kernel, no display.
set -u
HERE=$(cd "$(dirname "$0")" && pwd); SRC=${XIFB_MUX_DIR:-$HERE/../../kexts/XeGfxIntelFB}
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
mkdir -p "$T/IOKit/acpi"; : > "$T/IOKit/acpi/IOACPIPlatformDevice.h"; : > "$T/IOKit/IORegistryEntry.h"   # the test has its own
bad=0
for t in xifb_mux xifb_mux_acpi; do
  "${CXX:-clang++}" -std=c++17 -Wall -Wextra -Wno-unused-parameter -I"$T" -I"$SRC" "$HERE/host/${t}_test.cpp" -o "$T/t" || { echo "FAIL: build $t"; exit 1; }
  echo "== $t"; "$T/t" || bad=1
done
exit $bad
