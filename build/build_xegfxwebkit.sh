#!/bin/bash
# XeGfxWebKit.kext (optional Lilu plugin: Safari's GPU process may map XeGfx's Metal plugin; kexts/XeGfxWebKit).
# Needs MacKernelSDK and Lilu (DEPS, default ~/xps/build/deps). Output: out/XeGfxWebKit.kext. It goes in through the
# bootloader (OpenCore Kernel.Add after Lilu): Sandbox.kext is in the boot collection and loads before /L/E.
set -euo pipefail
R=$(cd "$(dirname "$0")/.." && pwd); S="$R/kexts/XeGfxWebKit"; OUT=${1:-$R/out}
DEPS=${DEPS:-$HOME/xps/build/deps}; SDK=$DEPS/MacKernelSDK; LILU=$DEPS/Lilu.kext/Contents/Resources
[ -d "$SDK" ] && [ -d "$LILU" ] || { echo "MacKernelSDK and Lilu are missing from $DEPS"; exit 1; }
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT; cp "$S"/*.cpp "$S/Info.plist" "$W/"; cd "$W"
NAME=XeGfxWebKit; BID=org.xegfx.XeGfxWebKit; VER=1.0.0
FLAGS=(-arch x86_64 -mkernel -nostdinc -fno-builtin -fno-common -fno-stack-protector -mmacosx-version-min=11.0 -mmmx -msse -msse2
       -DKERNEL -DKERNEL_PRIVATE -DDRIVER_PRIVATE -DAPPLE -DNeXT -DPRODUCT_NAME=$NAME -DMODULE_VERSION=$VER
       -isystem $SDK/Headers -I$LILU -O2 -g)
cat > info.c <<EOC
#include <mach/mach_types.h>
#include <mach/kmod.h>
extern kern_return_t ${NAME}_kern_start(kmod_info_t *ki, void *data);
extern kern_return_t ${NAME}_kern_stop(kmod_info_t *ki, void *data);
__attribute__((visibility("default"))) KMOD_EXPLICIT_DECL($BID, "$VER", ${NAME}_kern_start, ${NAME}_kern_stop)
__private_extern__ kmod_start_func_t *_realmain = 0;
__private_extern__ kmod_stop_func_t *_antimain = 0;
__private_extern__ int _kext_apple_cc = __APPLE_CC__;
EOC
clang "${FLAGS[@]}" -c info.c -o info.o
CXX=(-std=gnu++17 -nostdinc++ -fno-exceptions -fno-rtti -fapple-kext -fno-register-global-dtors-with-atexit -Wall -Wextra -Werror -Wno-deprecated-declarations -Wno-unused-parameter)
clang++ "${FLAGS[@]}" "${CXX[@]}" -c kern_start.cpp -o kern_start.o
clang++ "${FLAGS[@]}" -std=gnu++17 -nostdinc++ -fno-exceptions -fno-rtti -fapple-kext -fno-register-global-dtors-with-atexit -w -c $LILU/Library/plugin_start.cpp -o plugin_start.o
K=$NAME.kext; mkdir -p $K/Contents/MacOS; cp Info.plist $K/Contents/
clang++ -arch x86_64 -mkernel -nostdlib -static -Xlinker -kext -Xlinker -export_dynamic -mmacosx-version-min=11.0 \
  info.o kern_start.o plugin_start.o $SDK/Library/x86_64/libkmod.a -lcc_kext -o $K/Contents/MacOS/$NAME
# The bootloader links this kext by itself: one symbol that neither Lilu nor the kernel has and it is refused
# (___cxa_atexit in 0.1.4 and 0.1.5: "Prelinked injection ... Invalid Parameter").
KERNEL=${KERNEL:-/System/Library/Kernels/kernel}
if [ -f "$KERNEL" ]; then
  MISSING=$(comm -23 <(nm -u $K/Contents/MacOS/$NAME | sort -u) <(nm -gU "$KERNEL" "$DEPS/Lilu.kext/Contents/MacOS/Lilu" | awk 'NF==3{print $3}' | sort -u))
  [ -z "$MISSING" ] || { echo "$NAME needs symbols that neither the kernel nor Lilu has: $MISSING"; exit 1; }
fi
codesign -f -s - $K >/dev/null 2>&1 || true
plutil -lint $K/Contents/Info.plist >/dev/null
mkdir -p "$OUT"; rm -rf "$OUT/$K"; cp -R $K "$OUT/"
echo "$NAME $(md5 -q "$OUT/$K/Contents/MacOS/$NAME") $(stat -f %z "$OUT/$K/Contents/MacOS/$NAME") B -> $OUT/$K"
