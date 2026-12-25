#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
set -euo pipefail
T="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$T/../.." && pwd)"
D="$ROOT/kexts/XeGfxIntelFB"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
CXX="${CXX:-c++}"
for N in ddc clock catalog timing_packet eld extensions; do
    "$CXX" -std=c++17 -Wall -Wextra -Werror -I"$D" "$T/test_$N.cpp" -o "$WORK/test_$N"
    "$WORK/test_$N"
done
