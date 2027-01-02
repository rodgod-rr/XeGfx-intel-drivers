#!/bin/bash
# Builds plugin/xg_copy_spv.h from the .comp files here. Needs glslangValidator (GLSLANG=path).
set -euo pipefail
D=$(cd "$(dirname "$0")" && pwd); G=${GLSLANG:-glslangValidator}; T=$(mktemp -d); O="$D/../../plugin/xg_copy_spv.h"
{ echo "/* xg_copy_spv.h - made by tools/shaders/build.sh from the .comp files there; not edited by hand. */"
  for f in xg_copy_buffer xg_copy_image xg_copy_image8 xg_fill_linear xg_copy_raw; do
    "$G" -V --target-env vulkan1.2 --quiet -o "$T/$f.spv" "$D/$f.comp" >&2
    echo "static const uint32_t ${f}_spv[] = {"
    od -An -v -tx4 "$T/$f.spv" | sed -E 's/ +([0-9a-f]{8})/ 0x\1u,/g; s/^/   /'
    echo "};"
  done; } > "$T/out.h"
mv "$T/out.h" "$O"; echo "$O: $(wc -c < "$O") bytes"
