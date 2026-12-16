#!/bin/bash
# Junta o que foi compilado em $XB/pacote-<hora>, pronto para g15/instalar.sh (link $XB/pacote). Sem sudo; nao instala nada.
#   source $XB/env.sh && bash g15/empacotar.sh
set -euo pipefail
R=$(cd "$(dirname "$0")/.." && pwd); : "${XB:?source o env.sh da pasta de compilacao antes}"
P=$XB/pacotes/$(date +%Y%m%d-%H%M%S); G=/Library/GPUBundles/nvmtl-xe
mkdir -p "$P/kexts" "$P/nvmtl-xe" "$P/NVMTLDriverXe.bundle/Contents/MacOS"
ditto "$R/out/XeGfx.kext" "$P/kexts/XeGfx.kext"
ditto "$XB/kexts/XeGfxAccel/26/XeGfxAccel.kext" "$P/kexts/XeGfxAccel.kext"
ditto "$XB/kexts/XeGfxIntelFB/XeGfxIntelFB.kext" "$P/kexts/XeGfxIntelFB.kext"
ditto "$XB/kexts/XeGfxAGDC/XeGfxAGDC.kext" "$P/kexts/XeGfxAGDC.kext"
cp "$R/out/xgprobe" "$P/xgprobe"
cp "$XB/out/plugin/NVMTLDriver" "$P/NVMTLDriverXe.bundle/Contents/MacOS/NVMTLDriverXe"
cat > "$P/NVMTLDriverXe.bundle/Contents/Info.plist" <<'X'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>CFBundleExecutable</key><string>NVMTLDriverXe</string>
  <key>CFBundleIdentifier</key><string>org.watchthelight.NVMTLDriverXe</string>
  <key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
  <key>CFBundleName</key><string>NVMTLDriverXe</string>
  <key>CFBundlePackageType</key><string>BNDL</string>
  <key>CFBundleShortVersionString</key><string>0.1</string>
  <key>CFBundleVersion</key><string>0.1</string>
</dict></plist>
X
cp "$XB/userland/lib/libdrm.2.dylib" "$XB/userland/lib/libvulkan_intel.dylib" "$XB/out/xlate/libnvmtl_translate.dylib" "$P/nvmtl-xe/"
# o carregador Vulkan da Khronos que ja vem com o driver NVIDIA instalado
cp /Library/GPUBundles/nvmtl/libvulkan.1.4.362.dylib "$P/nvmtl-xe/libvulkan.dylib"
D=$(otool -L "$P/nvmtl-xe/libvulkan_intel.dylib" | awk '/libdrm/{print $1}')
install_name_tool -id $G/libdrm.2.dylib "$P/nvmtl-xe/libdrm.2.dylib" 2>/dev/null
install_name_tool -id $G/libvulkan_intel.dylib -change "$D" @loader_path/libdrm.2.dylib "$P/nvmtl-xe/libvulkan_intel.dylib" 2>/dev/null
codesign -f -s - "$P/nvmtl-xe/libdrm.2.dylib" "$P/nvmtl-xe/libvulkan_intel.dylib" "$P/NVMTLDriverXe.bundle" 2>/dev/null
for k in "$P"/kexts/*.kext; do codesign -f -s - "$k" 2>/dev/null; done
printf '{\n  "file_format_version": "1.0.1",\n  "ICD": { "library_path": "%s", "api_version": "1.4.363", "library_arch": "64" }\n}\n' $G/libvulkan_intel.dylib > "$P/nvmtl-xe/intel_icd.json"
git -C "$R" describe --always --dirty > "$P/VERSAO"
( cd "$P" && find . -type f ! -name SHA256SUMS -print0 | sort -z | xargs -0 shasum -a 256 > SHA256SUMS )
ln -sfn "$P" "$XB/pacote"
echo "pacote: $P ($(wc -l < "$P/SHA256SUMS" | tr -d ' ') arquivos, $(du -sh "$P" | cut -f1))"
