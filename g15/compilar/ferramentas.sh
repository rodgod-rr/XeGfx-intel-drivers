#!/bin/bash
# g15/compilar/ferramentas.sh [etapa...]: ferramentas para compilar o Mesa ANV num Mac Intel sem Homebrew, sem sudo.
# Tudo em $XB/ferramentas: src/ (fontes), build/ (objetos), prefix/ (instalado), logs em $XB/logs. Rodar depois do fontes.sh.
# Etapas (na ordem; "tudo" = todas): python llvm spirv libclc glslang spirvtools clc
#   python  : CPython 3.12 standalone (astral) + venv com meson, ninja, mako, pyyaml, packaging
#   llvm    : LLVM+clang 23.1.7, só X86, bibliotecas estáticas (o mesa_clc liga nelas)
#   spirv   : SPIRV-LLVM-Translator llvm_release_230 (+ SPIRV-Headers)
#   libclc  : libclc spirv-mesa3d do mesmo llvm-project
#   glslang : glslangValidator 16.7.0 (sem SPIRV-Tools)
#   spirvtools: SPIRV-Tools v2026.5 com os SPIRV-Headers do DEPS dele (o mesa_clc exige)
#   clc     : mesa_clc e vtn_bindgen2 do próprio Mesa fixado ($XB/src/xe-userland/mesa)
# O g15/compilar/mesa.sh carrega o env.sh daqui. src/ e build/ podem ser apagados no fim.
set -euo pipefail
R=$(cd "$(dirname "$0")/../.." && pwd); . "$R/g15/compilar/env.sh"; R=$XB
F=$R/ferramentas; S=$F/src; B=$F/build; P=$F/prefix; L=$R/logs
mkdir -p "$S" "$B" "$P" "$L"
J=${J:-$(sysctl -n hw.ncpu)}
PYV=3.12.16+20261201; PYTAG=20261201
LLVMV=23.1.7
SPIRVB=llvm_release_230
GLSLV=16.7.0
SPVTV=v2026.5

baixa() { # url destino
  [ -s "$2" ] || curl -fsSL --retry 3 -o "$2.part" "$1" && { [ -s "$2" ] || mv "$2.part" "$2"; }
}

cat > "$F/env.sh" <<EOF
export PATH="$P/bin:$F/venv/bin:\$PATH"
export PKG_CONFIG_PATH="$P/lib/pkgconfig:$P/share/pkgconfig"
export CMAKE_PREFIX_PATH="$P"
EOF

etapa_python() {
  baixa "https://github.com/astral-sh/python-build-standalone/releases/download/$PYTAG/cpython-${PYV/+/%2B}-x86_64-apple-darwin-install_only.tar.gz" "$S/cpython.tar.gz"
  [ -x "$F/python/bin/python3" ] || tar -xzf "$S/cpython.tar.gz" -C "$F"
  [ -x "$F/venv/bin/python" ] || "$F/python/bin/python3" -m venv "$F/venv"
  "$F/venv/bin/pip" install -q --upgrade pip
  "$F/venv/bin/pip" install -q 'meson>=1.4' ninja mako pyyaml packaging pkgconf cmake
  "$F/venv/bin/python" --version; "$F/venv/bin/meson" --version; "$F/venv/bin/ninja" --version
}

etapa_llvm() {
  baixa "https://github.com/llvm/llvm-project/releases/download/llvmorg-$LLVMV/llvm-project-$LLVMV.src.tar.xz" "$S/llvm-project.tar.xz"
  [ -d "$S/llvm-project-$LLVMV.src/libc" ] || tar -xJf "$S/llvm-project.tar.xz" -C "$S" \
    "llvm-project-$LLVMV.src/llvm" "llvm-project-$LLVMV.src/clang" "llvm-project-$LLVMV.src/cmake" \
    "llvm-project-$LLVMV.src/libclc" "llvm-project-$LLVMV.src/third-party" "llvm-project-$LLVMV.src/libc"
  source "$F/env.sh"
  cmake -S "$S/llvm-project-$LLVMV.src/llvm" -B "$B/llvm" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$P" -DLLVM_ENABLE_PROJECTS=clang -DLLVM_TARGETS_TO_BUILD=X86 \
    -DLLVM_ENABLE_ASSERTIONS=OFF -DLLVM_ENABLE_RTTI=ON -DLLVM_ENABLE_ZSTD=OFF -DLLVM_ENABLE_ZLIB=OFF \
    -DLLVM_ENABLE_LIBXML2=OFF -DLLVM_ENABLE_TERMINFO=OFF -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF \
    -DLLVM_INCLUDE_EXAMPLES=OFF -DLLVM_INCLUDE_DOCS=OFF -DCLANG_INCLUDE_TESTS=OFF -DCLANG_ENABLE_ARCMT=OFF \
    -DCLANG_ENABLE_STATIC_ANALYZER=OFF -DLLVM_PARALLEL_LINK_JOBS=2 -DCMAKE_OSX_ARCHITECTURES=x86_64 > "$L/ferr-llvm-cmake.log" 2>&1
  nice ninja -C "$B/llvm" -j"$J" install > "$L/ferr-llvm.log" 2>&1
  "$P/bin/llvm-config" --version; "$P/bin/clang" --version | head -1
}

etapa_spirv() {
  [ -d "$S/SPIRV-LLVM-Translator" ] || git clone -q --depth 1 -b "$SPIRVB" https://github.com/KhronosGroup/SPIRV-LLVM-Translator.git "$S/SPIRV-LLVM-Translator"
  local hdr; hdr=$(cat "$S/SPIRV-LLVM-Translator/spirv-headers-tag.conf")
  [ -d "$S/SPIRV-Headers" ] || git clone -q https://github.com/KhronosGroup/SPIRV-Headers.git "$S/SPIRV-Headers"
  git -C "$S/SPIRV-Headers" checkout -q "$hdr"
  source "$F/env.sh"
  cmake -S "$S/SPIRV-LLVM-Translator" -B "$B/spirv" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$P" \
    -DLLVM_DIR="$P/lib/cmake/llvm" -DLLVM_EXTERNAL_SPIRV_HEADERS_SOURCE_DIR="$S/SPIRV-Headers" \
    -DLLVM_SPIRV_INCLUDE_TESTS=OFF -DBUILD_SHARED_LIBS=OFF > "$L/ferr-spirv-cmake.log" 2>&1
  nice ninja -C "$B/spirv" -j"$J" install > "$L/ferr-spirv.log" 2>&1
  "$P/bin/llvm-spirv" --version | head -2
}

etapa_libclc() {
  # LLVM 23: um alvo por build (LLVM_DEFAULT_TARGET_TRIPLE); o clang nao aceita "mesa3d" como SO do spirv64, entao
  # compila spirv64-unknown-unknown e instala com o nome que o Mesa procura (spirv64-mesa3d-.spv + libclc.pc).
  # O ar/ranlib da Apple nao le o bitcode do LLVM 23 (arquivos vazios): llvm-ar/llvm-ranlib.
  source "$F/env.sh"
  cmake -S "$S/llvm-project-$LLVMV.src/libclc" -B "$B/libclc" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$P" -DLLVM_DIR="$P/lib/cmake/llvm" -DLLVM_DEFAULT_TARGET_TRIPLE=spirv64-unknown-unknown \
    -DLLVM_SPIRV="$P/bin/llvm-spirv" -DCMAKE_CLC_COMPILER="$P/bin/clang" -DCMAKE_AR="$P/bin/llvm-ar" \
    -DCMAKE_RANLIB="$P/bin/llvm-ranlib" > "$L/ferr-libclc-cmake.log" 2>&1
  nice ninja -C "$B/libclc" -j"$J" install > "$L/ferr-libclc.log" 2>&1
  cp "$P/share/clc/spirv64-unknown-unknown/libclc.spv" "$P/share/clc/spirv64-mesa3d-.spv"
  mkdir -p "$P/share/pkgconfig"
  printf 'prefix=%s\nlibexecdir=${prefix}/share/clc\nincludedir=${prefix}/include\n\nName: libclc\nDescription: libclc (LLVM %s, spirv64)\nVersion: %s\nCflags: -I${includedir}\n' \
    "$P" "$LLVMV" "$LLVMV" > "$P/share/pkgconfig/libclc.pc"
  ls -la "$P/share/clc/spirv64-mesa3d-.spv"
}

etapa_glslang() {
  [ -d "$S/glslang" ] || git clone -q --depth 1 -b "$GLSLV" https://github.com/KhronosGroup/glslang.git "$S/glslang"
  source "$F/env.sh"
  cmake -S "$S/glslang" -B "$B/glslang" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$P" \
    -DENABLE_OPT=OFF -DGLSLANG_TESTS=OFF -DBUILD_SHARED_LIBS=OFF > "$L/ferr-glslang-cmake.log" 2>&1
  nice ninja -C "$B/glslang" -j"$J" install > "$L/ferr-glslang.log" 2>&1
  "$P/bin/glslangValidator" --version | head -1
}

etapa_spirvtools() {
  [ -d "$S/SPIRV-Tools" ] || git clone -q --depth 1 -b "$SPVTV" https://github.com/KhronosGroup/SPIRV-Tools.git "$S/SPIRV-Tools"
  local hdr; hdr=$(sed -n "s/.*'spirv_headers_revision': *'\([0-9a-f]*\)'.*/\1/p" "$S/SPIRV-Tools/DEPS")
  [ -d "$S/SPIRV-Tools/external/spirv-headers" ] || git clone -q https://github.com/KhronosGroup/SPIRV-Headers.git "$S/SPIRV-Tools/external/spirv-headers"
  git -C "$S/SPIRV-Tools/external/spirv-headers" checkout -q "$hdr"
  source "$F/env.sh"; export CC=/usr/bin/clang CXX=/usr/bin/clang++
  cmake -S "$S/SPIRV-Tools" -B "$B/spirvtools" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$P" \
    -DSPIRV_SKIP_TESTS=ON -DSPIRV_SKIP_EXECUTABLES=ON -DSPIRV_WERROR=OFF -DBUILD_SHARED_LIBS=OFF > "$L/ferr-spirvtools-cmake.log" 2>&1
  nice ninja -C "$B/spirvtools" -j"$J" install > "$L/ferr-spirvtools.log" 2>&1
  ls "$P/lib/pkgconfig" | grep -i spirv
}

etapa_clc() {
  source "$F/env.sh"
  export CC=/usr/bin/clang CXX=/usr/bin/clang++ OBJC=/usr/bin/clang OBJCXX=/usr/bin/clang++   # o clang do prefix vem antes no PATH e nao tem o SDK
  [ -f "$B/clc-native/build.ninja" ] || meson setup "$B/clc-native" "$R/src/xe-userland/mesa" -Dbuildtype=release -Dprefix="$P" \
    -Dllvm=enabled -Dshared-llvm=disabled -Dmesa-clc=enabled -Dinstall-mesa-clc=true -Dvulkan-drivers= -Dgallium-drivers= \
    -Dplatforms= -Degl=disabled -Dgbm=disabled -Dgles1=disabled -Dgles2=disabled -Dglx=disabled -Dopengl=false \
    -Dzstd=disabled -Dexpat=disabled > "$L/ferr-clc-setup.log" 2>&1
  nice ninja -C "$B/clc-native" -j"$J" src/compiler/clc/mesa_clc src/compiler/spirv/vtn_bindgen2 > "$L/ferr-clc.log" 2>&1
  cp "$B/clc-native/src/compiler/clc/mesa_clc" "$B/clc-native/src/compiler/spirv/vtn_bindgen2" "$P/bin/"
  ls -la "$P/bin/mesa_clc" "$P/bin/vtn_bindgen2"
}

[ $# -eq 0 ] && set -- tudo
for e in "$@"; do
  if [ "$e" = tudo ]; then for x in python llvm spirv libclc glslang spirvtools clc; do echo "== $x"; "etapa_$x"; done
  else echo "== $e"; "etapa_$e"; fi
done
