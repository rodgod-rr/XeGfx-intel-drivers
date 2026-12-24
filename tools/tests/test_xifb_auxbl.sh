#!/bin/bash
# The backlight over the eDP AUX channel (kexts/XeGfxIntelFB/xifb_auxbl.h) against a model of the panel. No kernel, no display.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
"${CXX:-/usr/bin/clang++}" -std=c++17 -Wall -Wextra -fsanitize=address,undefined -I"$HERE/../../kexts/XeGfxIntelFB" "$HERE/host/xifb_auxbl_test.cpp" -o "$T/t"; "$T/t"
