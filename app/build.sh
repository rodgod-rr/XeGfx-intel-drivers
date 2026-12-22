#!/bin/bash
# Builds "build/XeGfx Setup.app" with the Command Line Tools only: bash build.sh
set -euo pipefail
cd "$(dirname "$0")"; A="build/XeGfx Setup.app"; V=$(sed -n 's/^let appVersion = "\(.*\)"/\1/p' Sources/System.swift)
rm -rf "$A"; mkdir -p "$A/Contents/MacOS" "$A/Contents/Resources"; cp -R vendor/ "$A/Contents/Resources/"
swiftc -O -framework IOKit -parse-as-library -swift-version 5 -target x86_64-apple-macos13.0 -import-objc-header Sources/Bridge.h Sources/*.swift -o "$A/Contents/MacOS/XeGfxSetup"
cat > "$A/Contents/Info.plist" <<P
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleExecutable</key><string>XeGfxSetup</string><key>CFBundleIdentifier</key><string>io.github.rodgod-rr.XeGfxSetup</string>
<key>CFBundleName</key><string>XeGfx Setup</string><key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>$V</string><key>CFBundleVersion</key><string>$V</string>
<key>CFBundleLocalizations</key><array><string>en</string><string>pt-BR</string></array>
<key>LSMinimumSystemVersion</key><string>13.0</string><key>NSHighResolutionCapable</key><true/>
</dict></plist>
P
plutil -lint -s "$A/Contents/Info.plist"; codesign -f -s - "$A" 2>/dev/null; echo "ok: $A $V"
