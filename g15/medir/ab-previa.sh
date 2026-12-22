#!/bin/bash
# Defeito dos blocos (OpenGL no Chromium 126): repete a cena com variaveis do plugin, ate 3 ao mesmo tempo.
#   CHROME=<executavel> ab-previa.sh <pasta> "nome VAR=1 VAR2=0" "nome2 ..."     fotos em <pasta>/<nome>/fNN.png
D="$(dirname "$0")"
P="$1"
shift
porta=9400
for item in "$@"; do
  nome="${item%% *}"
  vars="${item#"$nome"}"
  porta=$((porta + 1))
  env NVMTL_PROCESS_ENV=1 $vars URL="${URL:-https://store.steampowered.com/}" Y="${Y:-1500}" ROLA=1 N=1 python3 "$D/previa-video.py" "$nome" "$porta" "$P/$nome" "--use-angle=${ANGLE:-gl}" > "$P-$nome.txt" 2>&1 &
done
wait
tail -qn 1 "$P"-*.txt
