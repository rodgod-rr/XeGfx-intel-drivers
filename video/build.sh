#!/bin/bash
# build.sh: the XeGfx video decoder test tools (out: $XEVIDEO_OUT, default ./out)
set -euo pipefail
cd "$(dirname "$0")"
O=${XEVIDEO_OUT:-$PWD/out}; mkdir -p "$O"
VK=${XEVIDEO_VK_INC:-$HOME/hackintosh-g15/downloads/xegfx-build/src/xe-userland/mesa/include}
CF="-O2 -Wall -Wno-unused-function -fvisibility=hidden -mmacosx-version-min=13.0 -I$VK"
xcrun clang $CF -o "$O/xeh264test" tools/xeh264test.c src/xeh264dec.c src/h264parse.c src/xehost.c -framework CoreFoundation
HOST="src/xehost.c -framework CoreFoundation"
HEVC="src/xehevcdec.c src/hevcparse.c src/xevk.c"
AV1="src/xeav1dec.c src/av1parse.c"
VTSRC="vt/xevt.c vt/xevtenc.c vt/xelowlat.c src/xeenc.c src/xehost.c src/xeh264dec.c src/h264parse.c src/xevp9dec.c src/vp9parse.c $HEVC $AV1"
FW="-framework IOKit -framework Accelerate -framework VideoToolbox -framework CoreMedia -framework CoreVideo -framework CoreFoundation"
# the VideoToolbox decoder, loaded by the Metal plugin's libnmxvt hook (NMXVT_Register)
xcrun clang $CF -dynamiclib -install_name @rpath/libnmxvt.dylib -o "$O/libnmxvt.dylib" $VTSRC $FW
xcrun clang $CF -o "$O/xevttest" tools/xevttest.c $VTSRC $FW
xcrun clang $CF -o "$O/xevtvp9test" tools/xevtvp9test.c $VTSRC $FW
xcrun clang $CF -o "$O/xevp9test" tools/xevp9test.c src/xevp9dec.c src/vp9parse.c $HOST
xcrun swiftc -O -o "$O/h264ref" tools/h264ref.swift
xcrun clang $CF -o "$O/xehevctest" tools/xehevctest.c $HEVC $HOST
xcrun clang $CF -o "$O/xeav1test" tools/xeav1test.c $AV1 src/xevk.c $HOST
xcrun swiftc -O -o "$O/hevcref" tools/hevcref.swift
xcrun clang $CF -o "$O/xeenctest" tools/xeenctest.c src/xeenc.c
xcrun clang $CF -fobjc-arc -o "$O/xevtenctest" tools/xevtenctest.m $VTSRC $FW -framework AVFoundation -framework Foundation
xcrun swiftc -O -o "$O/encpsnr" tools/encpsnr.swift
xcrun clang $CF -fobjc-arc -o "$O/xevtmovtest" tools/xevtmovtest.m $VTSRC $FW -framework AVFoundation -framework Foundation
xcrun clang $CF -fobjc-arc -o "$O/xevtpair" tools/xevtpair.m $VTSRC $FW -framework AVFoundation -framework Foundation -framework Metal
echo "built: $O/xeh264test $O/xevp9test $O/h264ref $O/libnmxvt.dylib $O/xevttest"
