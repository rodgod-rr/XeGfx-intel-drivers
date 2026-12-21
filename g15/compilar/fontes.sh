#!/bin/bash
# Baixa (clones rasos) as fontes nas revisoes fixadas em $XB/src e aplica os patches da Mesa e do libdrm.
#   bash g15/compilar/fontes.sh <pasta do i915-port>/fontes   (de la vem drm-kmod, mesa e libdrm por git worktree, e o firmware)
R=$(cd "$(dirname "$0")/../.." && pwd); . "$R/g15/compilar/env.sh"; P=${1:?pasta das fontes do i915-port}; S=$XB/src
mkdir -p "$S/xe-src/linux-firmware" "$S/xe-userland" "$S/deps" "$XB/logs"
git -C "$P/drm-kmod" worktree add -q --detach "$S/xe-src/drm-kmod" c16de0f9fa84f70b9551f69fde837a7f3a73c0e9 && echo "ok drm-kmod"
pega() { # url destino commit [sparse...]
  local u=$1 d=$2 c=$3; shift 3
  git init -q "$d" && git -C "$d" remote add origin "$u" || return 1
  [ $# -gt 0 ] && git -C "$d" sparse-checkout set "$@"
  git -C "$d" fetch -q --depth 1 --filter=blob:none origin "$c" && git -C "$d" checkout -q FETCH_HEAD && echo "ok $d $(git -C "$d" rev-parse --short HEAD)" || echo "FALHOU $d"
}
pega https://github.com/freebsd/freebsd-src.git $S/xe-src/freebsd d2145e9b96448da34d3cfede24c509af6d830c92 sys &
pega https://github.com/watchthelight-labs/WTLKcAbi.git $S/kcabi 99808a2dcd645b971eaa19a65ca9e94682892ddb &
pega https://github.com/NVIDIA/open-gpu-kernel-modules.git $S/deps/open-gpu-615.78.08 refs/tags/615.78.08 &
for x in mesa:bffd91947efc1932da99aca69fc540d6d4201b0c drm:b97cbde15c5c3abfe44d78e8f57139e50f612fec; do
  n=${x%%:*}; r=$n; [ $n = drm ] && r=libdrm
  git -C $P/$r worktree add -q --detach $S/xe-userland/$n ${x#*:} && echo "ok $n" || echo "FALHOU $n"
done
ln -sfn $HOME/hackintosh-g15/downloads/vulkan-headers $S/deps/Vulkan-Headers
cp $P/../firmware/i915/tgl_guc_70.bin $P/../firmware/i915/tgl_huc.bin $P/../firmware/LICENSE.i915 $S/xe-src/linux-firmware/
wait
git -C "$S/xe-userland/mesa" apply "$R/package/patches/mesa-on-bffd919.patch"
# o patch do pacote esqueceu este arquivo novo; ele vem do patch completo do WTLIntelGfx
git -C "$S/xe-userland/mesa" apply --include='src/drm-shim/drm_shim_darwin.c' "$R/userland/patches/mesa-macos.patch"
# fila de video do ANV ligada por padrao (o decodificador do VideoToolbox, video/)
git -C "$S/xe-userland/mesa" apply "$R/package/patches/mesa-video-decode-default.patch"
git -C "$S/xe-userland/drm" apply "$R/package/patches/libdrm-on-b97cbde.patch"
# sandbox de app (QuickTime, Safari): libdrm acha os nos sem listar /dev/dri e, se abrir o no for negado, abre pelo XGDR (seletor 5); a Mesa fecha pelo libdrm
git -C "$S/xe-userland/drm" apply "$R/package/patches/libdrm-dri-sandbox.patch"
git -C "$S/xe-userland/mesa" apply "$R/package/patches/mesa-drm-close-sandbox.patch"
# AV1: cada referencia com o proprio tamanho (escala entre camadas espaciais / troca de resolucao sem quadro-chave)
git -C "$S/xe-userland/mesa" apply "$R/package/patches/mesa-av1-reference-scaling.patch"
echo FIM
