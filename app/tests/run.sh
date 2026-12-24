#!/bin/bash
# The app's tests, in a throwaway folder and without root: RCODESIGN=<binary> INJECTOR=<AMFIAnchor's tools/make_injector.py> bash tests/run.sh
# They need the certificates (not the private key) of a key made by the app: KEYS=<folder>, this Mac's own by default.
set -euo pipefail
cd "$(dirname "$0")/.."; R=${RCODESIGN:-$PWD/build/XeGfx Setup.app/Contents/Resources/rcodesign}; I=${INJECTOR:-$PWD/../amfianchor-0.1.2/repo/tools/make_injector.py}
K=${KEYS:-/Library/Application Support/XeGfx Setup Signing}; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
mkdir "$T/kh"; cp "$K/root.pem" "$K/intermediate.pem" "$K/leaf.pem" "$T/kh/"; cp -R vendor/AMFIAnchor.kext vendor/IntelHybridCores.kext "$T/"
S=(); for f in Diagnosis EFI GPUTable Kexts Known Mux Report Signer Stick System Update; do S+=("Sources/$f.swift"); done
swiftc -Onone -framework IOKit -framework Metal -swift-version 5 -target x86_64-apple-macos13.0 -import-objc-header Sources/Bridge.h "${S[@]}" tests/main.swift -o "$T/testes"
cd "$T"; ./testes "$R" "$I" -keyHome "$T/kh" | tee t.txt | grep -v '^ok ' || true
n=$(grep -c '^ok ' t.txt || true); if grep -qv '^ok ' t.txt; then echo "$n ok, and the lines above"; exit 1; fi; echo "$n ok"
