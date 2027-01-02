#!/bin/bash
# Baixa (clones rasos) as fontes nas revisoes fixadas em $XB/src e aplica os patches da Mesa e do libdrm.
#   bash g15/compilar/fontes.sh
R=$(cd "$(dirname "$0")/../.." && pwd); . "$R/g15/compilar/env.sh"; S=$XB/src
mkdir -p "$S/xe-src/linux-firmware" "$S/xe-userland" "$S/deps" "$XB/logs"
pega() { # url destino commit [sparse...]
  local u=$1 d=$2 c=$3; shift 3
  git init -q "$d" && git -C "$d" remote add origin "$u" || return 1
  [ $# -gt 0 ] && git -C "$d" sparse-checkout set "$@"
  git -C "$d" fetch -q --depth 1 --filter=blob:none origin "$c" && git -C "$d" checkout -q FETCH_HEAD && echo "ok $d $(git -C "$d" rev-parse --short HEAD)" || echo "FALHOU $d"
}
pega https://github.com/freebsd/drm-kmod.git $S/xe-src/drm-kmod c16de0f9fa84f70b9551f69fde837a7f3a73c0e9 &
pega https://github.com/freebsd/freebsd-src.git $S/xe-src/freebsd d2145e9b96448da34d3cfede24c509af6d830c92 sys &
pega https://github.com/watchthelight-labs/WTLKcAbi.git $S/kcabi 99808a2dcd645b971eaa19a65ca9e94682892ddb &
pega https://github.com/NVIDIA/open-gpu-kernel-modules.git $S/deps/open-gpu-615.78.08 refs/tags/615.78.08 &
pega https://gitlab.freedesktop.org/mesa/mesa.git $S/xe-userland/mesa bffd91947efc1932da99aca69fc540d6d4201b0c &
pega https://gitlab.freedesktop.org/mesa/drm.git $S/xe-userland/drm b97cbde15c5c3abfe44d78e8f57139e50f612fec &
ln -sfn $HOME/hackintosh-g15/downloads/vulkan-headers $S/deps/Vulkan-Headers
# GuC de cada familia (o i915 pede o dela: TGL/RKL a 70.1.1, ADL/RPL-S, ADL/RPL-P, MTL/ARL) e o HuC, que e um so; LICENSE.i915 permite redistribuir
FW=$(mktemp -d); git init -q "$FW" && git -C "$FW" remote add origin https://gitlab.com/kernel-firmware/linux-firmware.git
git -C "$FW" sparse-checkout set --no-cone /i915/tgl_guc_70.bin /i915/tgl_guc_70.1.1.bin /i915/adlp_guc_70.bin /i915/mtl_guc_70.bin /i915/tgl_huc.bin /LICENSES/LICENSE.i915
git -C "$FW" fetch -q --depth 1 --filter=blob:none origin 69bc1ab24120d05e10f9a223f7ef49a517d0cbf1 && git -C "$FW" checkout -q FETCH_HEAD &&
  cp "$FW"/i915/*.bin "$FW/LICENSES/LICENSE.i915" $S/xe-src/linux-firmware/ && echo "ok firmware" || echo "FALHOU firmware"
rm -rf "$FW"
wait
git -C "$S/xe-userland/mesa" apply "$R/package/patches/mesa-on-bffd919.patch"
# o patch do pacote esqueceu este arquivo novo; ele vem do patch completo do WTLIntelGfx
git -C "$S/xe-userland/mesa" apply --include='src/drm-shim/drm_shim_darwin.c' "$R/userland/patches/mesa-macos.patch"
# fila de video do ANV ligada por padrao (o decodificador do VideoToolbox, video/)
git -C "$S/xe-userland/mesa" apply "$R/package/patches/mesa-video-decode-default.patch"
git -C "$S/xe-userland/drm" apply "$R/package/patches/libdrm-on-b97cbde.patch"
# sandbox de app (QuickTime, Safari): libdrm acha os nos sem listar /dev/dri e, se abrir o no for negado, abre pelo XGDR (seletor 5); a Mesa fecha pelo libdrm (ja no mesa-on-bffd919.patch)
git -C "$S/xe-userland/drm" apply "$R/package/patches/libdrm-dri-sandbox.patch"
# AV1: cada referencia com o proprio tamanho (escala entre camadas espaciais / troca de resolucao sem quadro-chave)
git -C "$S/xe-userland/mesa" apply "$R/package/patches/mesa-av1-reference-scaling.patch"
# a tabela de estados sem arquivo temporario: a sandbox da GPU do Chromium nega o arquivo (issue 3)
git -C "$S/xe-userland/mesa" apply "$R/package/patches/mesa-state-table-sandbox.patch"
# prioridade de cada fila do Metal e pontos de troca entre as passagens
git -C "$S/xe-userland/mesa" apply "$R/package/patches/mesa-priority-preemption.patch"
# cada envio lista so a memoria que o plugin diz usar (xegfx_anv_submit_list)
git -C "$S/xe-userland/mesa" apply "$R/package/patches/mesa-submit-list.patch"
# tabelas de constantes lidas em bloco (intel_nir_merge_constant_tables); so com XEGFX_CONST_TABLES=1, que o plugin poe
git -C "$S/xe-userland/mesa" apply "$R/package/patches/mesa-constant-tables.patch"
# um mapeamento de CPU por bloco de memoria, em vez de um por lista de comandos; so com XEGFX_SLAB_MAP=1, que o plugin poe
git -C "$S/xe-userland/mesa" apply "$R/package/patches/mesa-slab-map.patch"
# a espera por um envio usa o que o kernel responde (sem erro) em vez de perguntar pelo reset, e zera varias travas numa chamada
git -C "$S/xe-userland/mesa" apply "$R/package/patches/mesa-wait-report.patch"
# correcoes oficiais posteriores (dica de baixa latencia do GuC, desligada; saidas de cor; scratch; escalonador) e o clear rapido em MSAA de 8/16 bits
git -C "$S/xe-userland/mesa" apply "$R/package/patches/mesa-fixes-20261224.patch"
# memoria importada que espera para morrer sai da lista dos envios seguintes (issue 21)
git -C "$S/xe-userland/mesa" apply "$R/package/patches/mesa-memory-unlist.patch"
# barreiras que deixam em paz o cache de instrucoes e a tabela AUX; so com XEGFX_LIGHT_BARRIERS=1, que o plugin poe
git -C "$S/xe-userland/mesa" apply "$R/package/patches/mesa-light-barriers.patch"
# a lista de comandos comeca em 128 KB em vez de 8; so quando o plugin liga (xegfx_anv_set_large_batches)
git -C "$S/xe-userland/mesa" apply "$R/package/patches/mesa-large-batches.patch"
# fragmento com mais de 16 entradas e point_coord ou primitive_id derrubava o app ao criar o pipeline; point_coord ficava ligado para os pontos seguintes (oficiais 0672281a5 e 711d016b5)
git -C "$S/xe-userland/mesa" apply "$R/package/patches/mesa-fixes-20261226.patch"
# metade de 16 bits igual para todos os pixels gravada no registrador inteiro, para a copia sumir (video do WindowServer -18 %); XEGFX_FULL_SCALAR_HF=0 desliga
git -C "$S/xe-userland/mesa" apply "$R/package/patches/mesa-full-scalar-halves.patch"
# um programa de calculo que so le poucos registradores recebe so esses (frente 2, 31/12: preenchimento e copia do MoltenVK em dobro)
git -C "$S/xe-userland/mesa" apply "$R/package/patches/mesa-compute-registers.patch"
# WindowServer e Chromium em 4K (frente 2, 31/12 e 01/01): tabela lida uma vez por thread, so com XEGFX_FLAT_UNIFORM, que o plugin poe; cor calculada em 16 bits escrita em 16 (XEGFX_HALF_COLOR=0 desliga)
git -C "$S/xe-userland/mesa" apply "$R/package/patches/mesa-half-colour-and-flat-tables.patch"
echo FIM
