#!/bin/bash
# Junta o que foi compilado em $XB/pacote-<hora>, pronto para g15/instalar.sh (link $XB/pacote). Sem sudo; nao instala nada.
#   source $XB/env.sh && bash g15/empacotar.sh
#   XEGFX_IDS="a7a0 46a6" bash g15/empacotar.sh    outra maquina, sem o device-id falso: os kexts casam com esses ids Intel reais.
# Sem XEGFX_IDS vale o id falso ffff, que so existe com a EFI de teste: e o modo seguro, o driver nunca pega a GPU num boot comum.
set -euo pipefail
R=$(cd "$(dirname "$0")/.." && pwd); : "${XB:?source o env.sh da pasta de compilacao antes}"
P=$XB/pacotes/$(date +%Y%m%d-%H%M%S); G=/Library/GPUBundles/nvmtl-xe
# peca mais velha que o codigo: o pacote sairia com a versao anterior sem avisar (24/12, plugin). VELHO=1 aceita.
velho() { local b=$1 f; shift; f=$(find "$@" -type f \( -name '*.m' -o -name '*.c' -o -name '*.cpp' -o -name '*.h' -o -name '*.mm' -o -name '*.rs' -o -name 'Cargo.*' \) -newer "$b" 2>/dev/null | head -1)
  [ -z "$f" ] || { echo "compile de novo: $(basename "$b") e mais velho que ${f#$R/}"; [ -n "${VELHO:-}" ] || exit 1; }; }
velho "${XEGFX_OUT:-$XB/out}/plugin/NVMTLDriver" "$R/plugin"
# o plugin de diagnostico le pedidos e escreve em /tmp: so o de entrega vai no pacote (02/01 quase saiu um). DEV=1 aceita
grep -aq 'NVMTL_FLAVOR=release' "${XEGFX_OUT:-$XB/out}/plugin/NVMTLDriver" || { echo "o plugin nao e o de entrega: RELEASE=1 bash build/build_plugin.sh"; [ -n "${DEV:-}" ] || exit 1; }
# o tradutor tambem: o pacote de 31/12 saiu com um de 28/12 (copia-pixel dava 15 de 22). So src conta: os testes nao entram nele
velho "${XEGFX_OUT:-$XB/out}/xlate/libnvmtl_translate.dylib" "$R/translator/translator/src" "$R/translator/wrapper"
[ -n "${XEGFX_KEXTS:-}" ] || { velho "$R/out/XeGfx.kext/Contents/MacOS/XeGfx" "$R/shim/src" "$R/shim/include"
  for k in XeGfxIntelFB XeGfxAGDC; do velho "$XB/kexts/$k/$k.kext/Contents/MacOS/$k" "$R/kexts/$k"; done; velho "$XB/kexts/XeGfxAccel/26/XeGfxAccel.kext/Contents/MacOS/XeGfxAccel" "$R/kexts/XeGfxAccel"; }
mkdir -p "$P/kexts" "$P/nvmtl-xe" "$P/NVMTLDriverXe.bundle/Contents/MacOS"
O=${XEGFX_OUT:-$XB/out}   # saida do plugin e do tradutor
if [ -n "${XEGFX_KEXTS:-}" ]; then   # pacote anterior: mesmos kexts e xgprobe, so o plugin e o tradutor sao novos
  ( cd "$XEGFX_KEXTS" && grep -E ' \./(kexts/|xgprobe)' SHA256SUMS | shasum -a 256 -c --quiet ) || { echo "kexts de $XEGFX_KEXTS nao conferem"; exit 1; }
  ditto "$XEGFX_KEXTS/kexts" "$P/kexts"; XGPROBE=$XEGFX_KEXTS/xgprobe; XGBOX=$XEGFX_KEXTS/xgbox
else
  XGPROBE=$R/out/xgprobe; XGBOX=$R/out/xgbox
  ditto "$R/out/XeGfx.kext" "$P/kexts/XeGfx.kext"
  ditto "$XB/kexts/XeGfxAccel/26/XeGfxAccel.kext" "$P/kexts/XeGfxAccel.kext"
  ditto "$XB/kexts/XeGfxIntelFB/XeGfxIntelFB.kext" "$P/kexts/XeGfxIntelFB.kext"
  ditto "$XB/kexts/XeGfxAGDC/XeGfxAGDC.kext" "$P/kexts/XeGfxAGDC.kext"
fi
if [ -n "${XEGFX_IDS:-}" ]; then
  casa=; for i in $XEGFX_IDS; do
    [[ "$i" =~ ^[0-9a-fA-F]{4}$ ]] || { echo "id invalido: $i (use 4 digitos hexadecimais, ex.: a7a0)"; exit 1; }
    casa="$casa${casa:+ }0x$(echo "$i" | tr A-F a-f)8086"; done
  n=0; for k in "$P"/kexts/*.kext; do f=$k/Contents/Info.plist; plutil -convert xml1 "$f"
    for c in $(/usr/libexec/PlistBuddy -c 'Print :IOKitPersonalities' "$f" | sed -n 's/^    \([A-Za-z0-9]*\) = Dict {$/\1/p'); do
      for campo in IOPCIPrimaryMatch IOPCIMatch; do   # a tela usa IOPCIMatch
        [ "$(/usr/libexec/PlistBuddy -c "Print :IOKitPersonalities:$c:$campo" "$f" 2>/dev/null)" = 0xffff8086 ] || continue
        /usr/libexec/PlistBuddy -c "Set :IOKitPersonalities:$c:$campo $casa" "$f"; n=$((n+1)); done; done; done
  [ "$n" = 4 ] || { echo "esperava 4 kexts com o id ffff, achei $n"; exit 1; }
  echo "ids: $casa (nucleo e tela so entram com xegfxboot=1; o acelerador, so depois que o nucleo reserva a GPU)"
fi
cp "$XGPROBE" "$P/xgprobe"; [ ! -f "$XGBOX" ] || cp "$XGBOX" "$P/xgbox"   # a package from before 0.3.3 has no recorder
for t in mtlprobe mtlbench; do
  xcrun clang -arch x86_64 -fobjc-arc -O2 -mmacosx-version-min=15.0 "$R/userland/tools/$t.m" -o "$P/$t" -framework Foundation -framework Metal -framework IOKit -framework IOSurface
done

cp "$O/plugin/NVMTLDriver" "$P/NVMTLDriverXe.bundle/Contents/MacOS/NVMTLDriverXe"
# leitor de AIR fora do processo, usado quando o de dentro (air-runtime) recusa uma biblioteca
xcrun clang -arch x86_64 -mmacosx-version-min=15.0 -O2 -Wall -Wextra -Werror -o "$P/NVMTLDriverXe.bundle/Contents/MacOS/nvmtl-air-dis" "$R/plugin/air_dis.c"
codesign -f -s - "$P/NVMTLDriverXe.bundle/Contents/MacOS/nvmtl-air-dis" 2>/dev/null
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
# leitor de AIR (libLLVM) que o plugin abre em air-runtime/; sem ele nenhum shader e traduzido e o WindowServer aborta.
# Vem do driver NVIDIA instalado, com as licencas (Apache-2.0 com excecao LLVM; zstd BSD)
N=/Library/GPUBundles/NVMTLDriver.bundle/Contents
[ -f "$N/MacOS/air-runtime/libLLVM.dylib" ] || { echo "falta $N/MacOS/air-runtime"; exit 1; }
mkdir -p "$P/NVMTLDriverXe.bundle/Contents/Resources"
for d in MacOS Resources; do
  mkdir -p "$P/NVMTLDriverXe.bundle/Contents/$d/air-runtime"   # cp -X: sem os atributos do arquivo instalado
  cp -X "$N/$d/air-runtime/"* "$P/NVMTLDriverXe.bundle/Contents/$d/air-runtime/"
done
# o LLVM embutido usa so o proprio codigo: sem isto, num app que ja abriu o LLVM da Apple, ele chamava pedacos do outro e caia
L="$P/NVMTLDriverXe.bundle/Contents/MacOS/air-runtime/libLLVM.dylib"
python3 -I "$R/build/llvm_alone.py" "$N/MacOS/air-runtime/libLLVM.dylib" "$L" || { echo "ERRO: libLLVM nao isolado"; exit 1; }
codesign -f -s - "$L" 2>/dev/null; codesign --verify --strict "$L" || exit 1
printf 'libLLVM.dylib was changed for XeGfx (build/llvm_alone.py): its weak symbols are bound to the library itself instead of being shared\nwith the other LLVM libraries of the process, except operator new and delete. No code was changed. The license is in LLVM-LICENSE.txt.\n' > "$P/NVMTLDriverXe.bundle/Contents/Resources/air-runtime/LLVM-CHANGES.txt"
# o Mesa do pacote tem de ter todas as funcoes que o plugin procura nele (em 25/12 saiu um pacote com o Mesa anterior)
for f in $(grep -oE '"xegfx_anv_[a-z_]+"' "$R/plugin/nvmtl_vk.c" | tr -d '"' | sort -u); do
  nm -gU "$XB/userland/lib/libvulkan_intel.dylib" | grep -q "_$f\$" || { echo "ERRO: userland/lib/libvulkan_intel.dylib nao tem $f: copie o Mesa novo de userland-prova/lib"; exit 1; }
done
cp "$XB/userland/lib/libdrm.2.dylib" "$XB/userland/lib/libvulkan_intel.dylib" "$O/xlate/libnvmtl_translate.dylib" "$P/nvmtl-xe/"
# o carregador Vulkan da Khronos que ja vem com o driver NVIDIA instalado
cp /Library/GPUBundles/nvmtl/libvulkan.1.4.362.dylib "$P/nvmtl-xe/libvulkan.dylib"
# decodificador H.264 do VideoToolbox (video/), carregado pelo gancho libnmxvt do plugin
XEVIDEO_OUT=$O/video bash "$R/video/build.sh" >/dev/null
cp "$O/video/libnmxvt.dylib" "$P/nvmtl-xe/libnmxvt.dylib"; install_name_tool -id $G/libnmxvt.dylib "$P/nvmtl-xe/libnmxvt.dylib" 2>/dev/null
codesign -f -s - "$P/nvmtl-xe/libnmxvt.dylib" 2>/dev/null
D=$(otool -L "$P/nvmtl-xe/libvulkan_intel.dylib" | awk '/libdrm/{print $1}')
install_name_tool -id $G/libdrm.2.dylib "$P/nvmtl-xe/libdrm.2.dylib" 2>/dev/null
install_name_tool -id $G/libvulkan_intel.dylib -change "$D" @loader_path/libdrm.2.dylib "$P/nvmtl-xe/libvulkan_intel.dylib" 2>/dev/null
codesign -f -s - "$P/nvmtl-xe/libdrm.2.dylib" "$P/nvmtl-xe/libvulkan_intel.dylib" "$P/NVMTLDriverXe.bundle" 2>/dev/null
[ -n "${XEGFX_KEXTS:-}" ] || for k in "$P"/kexts/*.kext; do codesign -f -s - "$k" 2>/dev/null; done
printf '{\n  "file_format_version": "1.0.1",\n  "ICD": { "library_path": "%s", "api_version": "1.4.363", "library_arch": "64" }\n}\n' $G/libvulkan_intel.dylib > "$P/nvmtl-xe/intel_icd.json"
# prova antes de instalar: o plugin tem de ler a biblioteca do QuartzCore, a primeira que o WindowServer pede
xcrun clang -arch x86_64 -fobjc-arc -framework Foundation "$R/g15/leitor-teste.m" -o "$XB/leitor-teste"
# pasta de usuario vazia a cada prova: o plugin guarda o que leu em Library/Caches/nvmtl-xe, e com esse cache um plugin
# sem leitor tambem passaria (NVMTL_AIRCACHE nao serve: o build RELEASE apaga NVMTL_* ao abrir)
CFFIXED_USER_HOME=$(mktemp -d "${TMPDIR:-/tmp}/leitor.XXXXXX") \
"$XB/leitor-teste" "$P/NVMTLDriverXe.bundle/Contents/MacOS/NVMTLDriverXe" "$P/nvmtl-xe/libnvmtl_translate.dylib" \
  /System/Library/Frameworks/QuartzCore.framework/Resources/default.metallib || { echo "PACOTE RUIM: nao instale"; exit 1; }
# beta do mux: os dois kexts do nosso ramo do NullMoth, com a licenca deles; g15/instalar.sh mux os poe. SEM_MUX=1 deixa de fora
M=${XEGFX_MUX_KEXTS:-$R/../nullmoth-g15-341-painel}; S=${XEGFX_MUX_FONTE:-$R/../frente2/nullmoth-341}
if [ -z "${SEM_MUX:-}" ]; then
  ( cd "$M" && shasum -a 256 -c --quiet SHA256SUMS ) || { echo "kexts do mux em $M nao conferem"; exit 1; }
  c=$(grep -oE '[0-9a-f]{8}' "$M/ORIGEM" | head -1); git -C "$S" cat-file -e "$c^{commit}" || { echo "commit $c do mux nao esta em $S"; exit 1; }
  mkdir "$P/nullmoth-mux"; cp "$M/NVRM" "$M/NVRMFB" "$P/nullmoth-mux/"
  grep -q NVRMGC6Status "$M/NVRM" || echo "AVISO: o NVRM de $M nao tem o GC6: este pacote nao serve para a 0.3.1 (XEGFX_MUX_KEXTS, XEGFX_MUX_FONTE, XEGFX_MUX_RAMO)"
  git -C "$S" show "$c:kexts/NVRM/Info.plist" > "$P/nullmoth-mux/NVRM-Info.plist"; plutil -lint -s "$P/nullmoth-mux/NVRM-Info.plist"   # instalar.sh takes the new libraries from it
  for f in LICENSE NOTICE licenses/NVIDIA-open-gpu-kernel-modules-COPYING.txt; do git -C "$S" show "$c:$f" > "$P/nullmoth-mux/$(basename "$f")"; done
  printf 'NVRM and NVRMFB of the NullMoth NVIDIA driver (https://github.com/nullmoth/nvidia-macos-driver), v3.4.1, modified for the display mux and the GC6 power saving of hybrid laptops.\nNot made or supported by NullMoth. Beta. Source: https://github.com/rodgod-rr/nvidia-macos-driver, branch '"${XEGFX_MUX_RAMO:-g15-341}"', commit %s\nPolyForm Noncommercial License 1.0.0 (LICENSE here); parts from NVIDIA open-gpu-kernel-modules, MIT (NVIDIA-open-gpu-kernel-modules-COPYING.txt here).\n' "$(git -C "$S" rev-parse "$c")" > "$P/nullmoth-mux/README"
fi
git -C "$R" describe --always --dirty > "$P/VERSAO"
( cd "$P" && find . -type f ! -name SHA256SUMS -print0 | sort -z | xargs -0 shasum -a 256 > SHA256SUMS )
ln -sfn "$P" "$XB/pacote"
echo "pacote: $P ($(wc -l < "$P/SHA256SUMS" | tr -d ' ') arquivos, $(du -sh "$P" | cut -f1))"
