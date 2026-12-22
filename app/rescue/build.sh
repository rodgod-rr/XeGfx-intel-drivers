#!/bin/bash
# Builds and tests vendor/XeGfxRescue.efi: bash rescue/build.sh (Intel Mac)
set -euo pipefail
cd "$(dirname "$0")"; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
clang -target x86_64-unknown-windows -Os -Wall -ffreestanding -fshort-wchar -fno-builtin -fno-stack-protector -mno-red-zone -mno-stack-arg-probe -fno-asynchronous-unwind-tables -mno-sse -c rescue.c -o "$T/r.obj"
python3 link.py "$T/r.obj" "$T/r.efi"; clang -arch x86_64 -w test.c -o "$T/test"; "$T/test" "$T/r.efi" | sort | uniq -c; cp "$T/r.efi" ../vendor/XeGfxRescue.efi
