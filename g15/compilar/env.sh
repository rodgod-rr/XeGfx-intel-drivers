# Ambiente de compilacao do XeGfx no G15 (bash): source g15/compilar/env.sh; depois build/*.sh e g15/empacotar.sh
export XB=${XB:-$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")/../../.." && pwd)/xegfx-build}
export XEGFX_SRC=$XB/src/xe-src XEGFX_KCABI=$XB/src/kcabi XEGFX_JOBS=8
export SDKROOT=/Library/Developer/CommandLineTools/SDKs/MacOSX15.4.sdk
export OGKM=$XB/src/deps/open-gpu-615.78.08 OUTROOT=$XB/kexts
export XEGFX_DEPS=$XB/src/deps XEGFX_OUT=$XB/out XEGFX_DRM_INC=$XB/src/xe-userland/drm/include/drm
