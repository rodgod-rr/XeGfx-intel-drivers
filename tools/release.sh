#!/bin/bash
# bash tools/release.sh <version> : $XB/release/XeGfx-<version>.zip from the tested package ($XB/pacote). Installs and publishes nothing.
# The binaries are the tested ones. Only the build machine's paths inside them are replaced, byte for byte with the same length,
# then they are signed ad hoc again. An older output of the same version is moved aside, never deleted.
# Refuses while the fixed list of tests (g15/provas.py) is not complete for this package: the short list for a beta (a name with a dash),
# the whole one for a release. SEM_PROVAS=1 goes on without it, for a package nobody else will get.
set -euo pipefail
V=${1:?version, e.g. 0.1.0}; R=$(cd "$(dirname "$0")/.." && pwd); : "${XB:?source env.sh first}"
P=$(cd "$XB/pacote" && pwd -P); N=XeGfx-$V; O=$XB/release; T=$O/$N
grep -q dirty "$P/VERSAO" && { echo "the package was built from uncommitted files"; exit 1; }
[ -f "$P/nullmoth-mux/NVRM" ] || [ "${SEM_MUX:-}" = 1 ] || { echo "$P has no nullmoth-mux: the zip would miss the kexts for GC6 and the mux (SEM_MUX=1 goes on without them)"; exit 1; }
case $V in *-*) f=;; *) f=--final;; esac
[ "${SEM_PROVAS:-}" = 1 ] || python3 "$R/g15/provas.py" pronto $f || { echo "not tested enough for $V: see the list above"; exit 1; }
mkdir -p "$O"; OLD=$O/old-$(date +%Y%m%d-%H%M%S)
for i in "$T" "$T.zip" "$T.zip.sha256"; do if [ -e "$i" ]; then mkdir -p "$OLD"; mv "$i" "$OLD/"; fi; done
ditto "$P" "$T"; echo "v$V" > "$T/VERSAO"   # the tag comes after the build, so git describe still names the version before
# optional: XeGfxWebKit (Lilu plugin for Safari's GPU process), loaded by OpenCore, not by the installer
if [ -d "$R/out/XeGfxWebKit.kext" ]; then mkdir "$T/optional"; ditto "$R/out/XeGfxWebKit.kext" "$T/optional/XeGfxWebKit.kext"; fi
/usr/bin/python3 -I - "$T" "$HOME" <<'PY'
import os, sys
root, home = sys.argv[1], sys.argv[2].encode(); fill = (b'/build' + b'/' * len(home))[:len(home)]; n = 0
for d, _, fs in os.walk(root):
    for f in fs:
        p = os.path.join(d, f); b = open(p, 'rb').read()
        if home in b: n += b.count(home); open(p, 'wb').write(b.replace(home, fill))
print('build paths replaced:', n)
PY
for k in "$T"/kexts/*.kext "$T/NVMTLDriverXe.bundle" "$T"/nvmtl-xe/*.dylib "$T/mtlprobe" "$T/mtlbench" "$T/xgprobe" $(ls "$T/xgbox" 2>/dev/null) $(ls -d "$T"/optional/*.kext 2>/dev/null); do
  codesign -f -s - "$k" 2>/dev/null; codesign --verify --strict "$k"; done
cp "$R/g15/instalar.sh" "$R/g15/guarda.sh" "$R/g15/g15.xegfx.plist" "$R/tools/report.sh" "$R/tools/xegfx-mux" "$R/NOTICE" "$R/LICENSE" "$R/docs/INSTALL.md" "$R/docs/INSTALL.zh-CN.md" "$T/"
mkdir "$T/licenses"; cp "$R"/licenses/* "$T/licenses/"
cp "$R/translator/LICENSE" "$T/licenses/translator-LICENSE.txt"; cp "$R/translator/COPYING" "$T/licenses/translator-COPYING.txt"
( cd "$T" && find . -type f ! -name SHA256SUMS -print0 | sort -z | xargs -0 shasum -a 256 > SHA256SUMS )
if grep -rlaF "$HOME" "$T"; then echo "a local path is still in the package"; exit 1; fi
ditto -c -k --norsrc --keepParent "$T" "$T.zip"
( cd "$O" && shasum -a 256 "$N.zip" | tee "$N.zip.sha256" ); du -h "$T.zip"
