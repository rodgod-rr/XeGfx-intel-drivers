#!/bin/bash
# build.sh: the XeGfx video decoder test tools (out: $XEVIDEO_OUT, default ./out)
set -euo pipefail
cd "$(dirname "$0")"
O=${XEVIDEO_OUT:-$PWD/out}; mkdir -p "$O"
VK=${XEVIDEO_VK_INC:-$HOME/hackintosh-g15/downloads/xegfx-build/src/xe-userland/mesa/include}
CF="-O2 -Wall -Wno-unused-function -fvisibility=hidden -mmacosx-version-min=11.0 -I$VK"
xcrun clang $CF -o "$O/xeh264test" tools/xeh264test.c src/xeh264dec.c src/h264parse.c
xcrun swiftc -O -o "$O/h264ref" tools/h264ref.swift
echo "built: $O/xeh264test $O/h264ref"
