#!/bin/bash
# g15/instalar.sh mux and mux-voltar in a pretended /Library: the collection and the signing are stand-ins that can fail. Nothing on this machine is asked or changed.
set -u
R=$(cd "$(dirname "$0")/../.." && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; bad=0
KEXTS=${1:-$R/../nullmoth-g15-341-painel}   # any two different Mach-O files would do
[ -f "$KEXTS/NVRM" ] || { echo "skipped: no kexts in $KEXTS"; exit 0; }
awk -v T="$T" '/^case "\$ACAO" in/ { print "EXT=" T "/L/Extensions; GB=" T "/L/GPU; BASE=" T "/L/XeGfx; KC=" T "/L/aux.kc; NG=$BASE/nullmoth-antes; NMV=" T "/L/driver-version; FORA=$BASE/retirados/$RANDOM$RANDOM; PACOTE=" T "/P"
  print "raiz() { :; }; confere_pacote() { :; }; confere_assina() { :; }; sync() { :; }"
  print "assina_itens() { [ \"${FALHA:-}\" != assina ]; }; monta() { [ \"${FALHA:-}\" != monta ] || return 1; cat \"$EXT\"/*.kext/Contents/MacOS/* | shasum > \"$3\"; }" } { print }' "$R/g15/instalar.sh" > "$T/instalar.sh"
base() { rm -rf "$T/L" "$T/P"; mkdir -p "$T/L/Extensions" "$T/L/XeGfx" "$T/P/nullmoth-mux"; local k; cp "$KEXTS/NVRM" "$KEXTS/NVRMFB" "$T/P/nullmoth-mux/"
  for k in NVRM NVRMFB NVAccel; do mkdir -p "$T/L/Extensions/$k.kext/Contents/MacOS"; cp /bin/ls "$T/L/Extensions/$k.kext/Contents/MacOS/$k"
    /usr/libexec/PlistBuddy -c "Add :CFBundleIdentifier string com.nullmoth.$k" "$T/L/Extensions/$k.kext/Contents/Info.plist" >/dev/null; done
  mkdir -p "$T/L/Extensions/XeGfx.kext/Contents/MacOS"; echo x > "$T/L/Extensions/XeGfx.kext/Contents/MacOS/XeGfx"
  echo 3.4.1 > "$T/L/driver-version"; cat "$T/L/Extensions"/*.kext/Contents/MacOS/* | shasum > "$T/L/aux.kc"; }
soma() { ( cd "$T/L" && find Extensions aux.kc -type f | sort | xargs shasum | shasum | cut -c1-12 ); }
run() { bash "$T/instalar.sh" "$@" > "$T/out" 2>&1; }
ok() { if [ "$2" = "$3" ]; then echo "ok: $1"; else echo "BAD: $1 ($2, expected $3)"; tail -3 "$T/out"; bad=1; fi; }
ours() { cmp -s "$T/L/Extensions/NVRM.kext/Contents/MacOS/NVRM" "$KEXTS/NVRM" && cmp -s "$T/L/Extensions/NVRMFB.kext/Contents/MacOS/NVRMFB" "$KEXTS/NVRMFB" && echo yes || echo no; }
limpo() { find "$T/L" -name '*.novo' -o -name '*.g15-new' | wc -l | tr -d ' '; }

base; before=$(soma); run mux; ok "installs" "$?" 0; ok "our two binaries are there" "$(ours)" yes
ok "NVAccel untouched" "$(cmp -s /bin/ls "$T/L/Extensions/NVAccel.kext/Contents/MacOS/NVAccel" && echo yes)" yes
ok "collection rebuilt" "$(cat "$T/L/Extensions"/*.kext/Contents/MacOS/* | shasum | cmp -s - "$T/L/aux.kc" && echo yes)" yes; ok "nothing half made" "$(limpo)" 0
run mux; ok "twice: nothing to do" "$? $(grep -c 'ja estao' "$T/out")" "0 1"
run mux-voltar; ok "back" "$?" 0; ok "exactly as before" "$(soma)" "$before"
run mux-voltar; ok "back twice: nothing to undo" "$?" 1; ok "still as before" "$(soma)" "$before"
for f in assina monta; do base; before=$(soma); FALHA=$f run mux; ok "fails at $f" "$?" 1; ok "  as before" "$(soma)" "$before"; ok "  nothing half made" "$(limpo)" 0; done
base; before=$(soma); run mux; FALHA=monta run mux-voltar; ok "back without a new collection: the copy" "$?" 0; ok "  as before" "$(soma)" "$before"
for c in "echo 3.5 > $T/L/driver-version" "rm $T/L/driver-version" "rm -r $T/L/Extensions/NVAccel.kext" "rm -r $T/L/Extensions/XeGfx.kext" "rm -r $T/P/nullmoth-mux"; do
  base; eval "$c"; before=$(soma); run mux; ok "refused after: ${c%% *} ${c##*/}" "$?" 1; ok "  untouched" "$(soma)" "$before"; done
base; run mux; cp /bin/cat "$T/L/Extensions/NVRM.kext/Contents/MacOS/NVRM"; cat "$T/L/Extensions"/*.kext/Contents/MacOS/* | shasum > "$T/L/aux.kc"; before=$(soma); run mux; ok "over a newer NullMoth" "$? $(ours)" "0 yes"; run mux-voltar; ok "  back to the newer one" "$(soma)" "$before"
[ "$bad" = 0 ] && echo "all ok"; exit $bad
