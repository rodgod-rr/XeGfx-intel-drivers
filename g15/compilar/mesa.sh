#!/bin/bash
# libdrm + Mesa ANV do XeGfx, com as ferramentas do g15/compilar/ferramentas.sh (meson, mesa_clc, vtn_bindgen2)
# MESA_SRC: outra pasta com mesa e drm, por exemplo uma feita so com o fontes.sh; MESA_PREFIX: onde instalar
set -euo pipefail
R=$(cd "$(dirname "$0")/../.." && pwd); . "$R/g15/compilar/env.sh"; . "$XB/ferramentas/env.sh"
W=${MESA_SRC:-$XEGFX_SRC/../xe-userland}; W=$(cd $W && pwd); P=${MESA_PREFIX:-$XB/userland}; MIN=15.0
export CC=/usr/bin/clang CXX=/usr/bin/clang++ OBJC=/usr/bin/clang OBJCXX=/usr/bin/clang++ MACOSX_DEPLOYMENT_TARGET=$MIN
for o in drm mesa; do [ ! -d "${XB:?}/obj/$o" ] || mv "$XB/obj/$o" "$XB/obj/$o.$(date +%s)"; done
meson setup $XB/obj/drm $W/drm --prefix=$P --libdir=lib -Dbuildtype=release \
  -Dintel=disabled -Damdgpu=disabled -Dradeon=disabled -Dnouveau=disabled -Dvmwgfx=disabled -Domap=disabled -Dexynos=disabled \
  -Dtegra=disabled -Dvc4=disabled -Detnaviv=disabled -Dcairo-tests=disabled -Dman-pages=disabled -Dvalgrind=disabled -Dtests=false -Dinstall-test-programs=false
ninja -C $XB/obj/drm -j8; meson install -C $XB/obj/drm
export PKG_CONFIG_PATH="$P/lib/pkgconfig:$PKG_CONFIG_PATH"
M="-ffile-prefix-map=$W/mesa=/src"
meson setup $XB/obj/mesa $W/mesa --prefix=$P --libdir=lib -Dbuildtype=release -Db_ndebug=true \
  -Dvulkan-drivers=intel -Dgallium-drivers= -Dplatforms= -Dtools=drm-shim -Dllvm=disabled -Dmesa-clc=system -Dprecomp-compiler=system \
  -Dopengl=false -Dgles1=disabled -Dgles2=disabled -Degl=disabled -Dglx=disabled -Dglvnd=disabled -Dgbm=disabled \
  -Dvulkan-layers= -Dbuild-tests=false -Dexpat=disabled -Dzstd=disabled -Dlibunwind=disabled -Dlmsensors=disabled \
  -Dvalgrind=disabled -Dxlib-lease=disabled -Dgallium-rusticl=false -Dvideo-codecs=${VIDEO_CODECS-all} -Dspirv-tools=disabled -Dc_args="$M" -Dcpp_args="$M"
nice ninja -C $XB/obj/mesa -j8; meson install -C $XB/obj/mesa
