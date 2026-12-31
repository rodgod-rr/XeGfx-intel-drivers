#!/bin/bash
# What a sleep with the power cut takes from the panel's side (kexts/XeGfxIntelFB/xifb_lost.h) against a model of the registers;
# then the same with a mistake planted in a copy of the header, which must fail each time; then the display 13 sequence that
# calls it, and the order of the calls in panelUp(). No kernel, no display.
set -u
HERE=$(cd "$(dirname "$0")" && pwd); FB="$HERE/../../kexts/XeGfxIntelFB"; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
CXX=${CXX:-/usr/bin/clang++}; F="-std=c++17 -Wall -Wextra -fsanitize=address,undefined"; R=0
"$CXX" $F -I"$FB" "$HERE/host/xifb_lost_test.cpp" -o "$T/t" && "$T/t" || R=1
plant() { # name, sed expression
    mkdir "$T/$1"; sed -E "$2" "$FB/xifb_lost.h" > "$T/$1/xifb_lost.h"
    if cmp -s "$FB/xifb_lost.h" "$T/$1/xifb_lost.h"; then echo "FAIL planted: $1 changes nothing"; return 1; fi
    "$CXX" -std=c++17 -I"$T/$1" "$HERE/host/xifb_lost_test.cpp" -o "$T/$1/t" || { echo "FAIL planted: $1 does not build"; return 1; }
    if "$T/$1/t" > "$T/$1/out"; then echo "FAIL planted: $1 was not noticed"; return 1; fi
    echo "ok   planted: $1 is noticed"
}
P=()
plant one-lane '/TX_DW8/s/0x1626a0/0x1628a0/' & P+=($!)
plant init-first '/kXifbPhy\[\] = \{/a\
    { 0x162100, 0x162100, 1u << 31 },
' & P+=($!)
plant forgotten-reference 's/, \{ 0x162128, 0x162128, ~0u \}//' & P+=($!)
plant whole-register 's/\(h\.rd\(kXifbPhy\[i\]\.from\) & ~kXifbPhy\[i\]\.mask\) \| p\.v\[i\]/p.v[i]/' & P+=($!)
plant always-write 's/if \(lost & \(1u << i\)\) h\.wr/h.wr/' & P+=($!)
plant zero-kept 's/if \(period\) s\.period/s.period/' & P+=($!)
plant pwm-running 's/if \(c & \(1u << 31\)\) h\.wr\(pwm, c & ~\(1u << 31\)\);//' & P+=($!)
plant power-bits 's/\(c & ~kXifbPpCycle\) \| s\.cycle/s.cycle/' & P+=($!)
plant phy-any-field 's/^    if \(!xifbPhyGone\(h, p\)\) return 0;$//' & P+=($!)
plant phy-without-a-cut '/xifbPhyRestore\(H/,/^}/s/^    if \(!xifbPowerCut\(h, s\)\) return 0;$/    (void)s;/' & P+=($!)
plant cut-always 's/^    return c != ~0u && \(\(/    return c != ~0u \&\& (true || (/' & P+=($!)
plant ones-saved 's/^    if \(on == ~0u.*return;$//' & P+=($!)
plant phy-ones-saved 's/^    if \(c == ~0u \|\| /    if (/' & P+=($!)
plant ones-are-a-cut 's/^    return c != ~0u && /    return /' & P+=($!)
plant size-first 's/\{ 0x68180, 0x68188, 0x68194, 0x68170, 0x68174 \}/{ 0x68174, 0x68180, 0x68188, 0x68194, 0x68170 }/' & P+=($!)
plant scaler-off-written 's/if \(!\(p\.v\[0\] >> 31\) \|\| /if (/' & P+=($!)
plant scaler-always-write 's/^    if \(lost\) for /    for /' & P+=($!)
plant pipe-zero-written 's/if \(!p\.v\[i\] \|\| now == p/if (now == p/' & P+=($!)
plant pipe-always-write 's/ \|\| now == p\.v\[i\] \|\| now == ~0u\) continue/ || now == ~0u) continue/' & P+=($!)
plant pipe-ones-written 's/ \|\| now == p\.v\[i\] \|\| now == ~0u\) continue/ || now == p.v[i]) continue/' & P+=($!)
plant pipe-ones-saved 's/ if \(p\.v\[i\] == ~0u\) p\.v\[i\] = 0;//' & P+=($!)
plant pipe-one-only 's/kXifbPipe12\[\] = \{ 0x7003c, 0x45270 \}/kXifbPipe12[] = { 0x7003c }/' & P+=($!)
for p in "${P[@]}"; do wait "$p" || R=1; done
"$CXX" -std=c++17 "$HERE/../../g15/teste_dc13.cpp" -o "$T/dc13" && "$T/dc13" || R=1
plant13() { # the same for xifb_dc13.h
    mkdir -p "$T/$1/g15" "$T/$1/kexts/XeGfxIntelFB"; cp "$HERE/../../g15/teste_dc13.cpp" "$T/$1/g15/"; cp "$FB/xifb_lost.h" "$T/$1/kexts/XeGfxIntelFB/"
    sed -E "$2" "$FB/xifb_dc13.h" > "$T/$1/kexts/XeGfxIntelFB/xifb_dc13.h"
    if cmp -s "$FB/xifb_dc13.h" "$T/$1/kexts/XeGfxIntelFB/xifb_dc13.h"; then echo "FAIL planted: $1 changes nothing"; return 1; fi
    "$CXX" -std=c++17 "$T/$1/g15/teste_dc13.cpp" -o "$T/$1/t" || { echo "FAIL planted: $1 does not build"; return 1; }
    if "$T/$1/t" > "$T/$1/out"; then echo "FAIL planted: $1 was not noticed"; return 1; fi
    echo "ok   planted: $1 is noticed"
}
P=()
plant13 cmtg-as-in-0.3.1 's/^    h\.wr\(kXifbFuncCtl2, c & ~kXifbCmtgFollow\);$//' & P+=($!)
plant13 cmtg-running-left 's/ \|\| \(h\.rd\(kXifbCmtgCtl\) & \(1u << 31\)\)\) return 0;/) return 0;/' & P+=($!)
plant13 cmtg-whole-register 's/h\.wr\(kXifbFuncCtl2, c & ~kXifbCmtgFollow\)/h.wr(kXifbFuncCtl2, 0)/' & P+=($!)
plant13 cmtg-ones 's/if \(c == ~0u \|\| /if (/' & P+=($!)
plant13 cmtg-read-first 's/^    const uint32_t c = h\.rd\(kXifbFuncCtl2\);$/    const uint32_t g = h.rd(kXifbCmtgCtl), c = h.rd(kXifbFuncCtl2); (void)g;/' & P+=($!)
for p in "${P[@]}"; do wait "$p" || R=1; done
# panelUp(): each of these must be there once and after the one before
awk '/^    bool panelUp\(\) \{/ { on = 1 } on { print } on && /^    }$/ { exit }' "$FB/intelfb.cpp" > "$T/up"
L=0
for s in 'const bool cut = xifbPowerCut(lost' 'xifbPhyRestore(lost' 'wr(pllEn(s.dpll), rd(pllEn(s.dpll)) | (1u << 27))' 'xifbPpsRestore(lost' '        sinkOn();' 'wr(kPnlRegs[i], fPnlRegv[i])' 'xifbScalerRestore(lost, s.sc)' 'gRestore & 8 ? xifbPipe12Restore(lost, s.p12) : 0' 'xifbCmtgLeave(io)' '~3u) | s.dpll)' 'bool trained = sinkTrain(false);' 'wr(XIFB_TRANSCONF, s.conf)' \
         'wr(XIFB_P1_SURF, surf)' 'const bool cur = (gRestore & 4) && lostCursor()' 'xifbPwmRestore(lost' 'xifbPnlBlRestore(a, fPnlBl)' 'wr(fBlCtl + 8, s.blduty)' 'wr(fBlCtl, s.blctl)'; do
    N=$(grep -nF "$s" "$T/up" | cut -d: -f1); case $N in ''|*[!0-9]*) echo "FAIL panelUp: '$s' found on lines '$N'"; R=1; continue;; esac
    [ "$N" -gt "$L" ] || { echo "FAIL panelUp: '$s' comes too early"; R=1; }; L=$N
done
# dc9Up() on display 12: DC9 off, the PHY, then the wells, as icl_display_core_init()
awk '/^    void dc9Up\(\) \{/ { on = 1 } on { print } on && /^    }$/ { exit }' "$FB/intelfb.cpp" > "$T/up9"
L=0
for s in 'rd(0x45504) & ~8u)' 'xifbPhyRestore(io, fPhyKept, fSeqKept)' 'wr(0x45400, rd(0x45400) | (d.w1 & 2u))' 'dbufSlice(XIFB_DBUF_S1, true)' '| (d.w1 & q)'; do
    N=$(grep -nF "$s" "$T/up9" | cut -d: -f1); case $N in ''|*[!0-9]*) echo "FAIL dc9Up: '$s' found on lines '$N'"; R=1; continue;; esac
    [ "$N" -gt "$L" ] || { echo "FAIL dc9Up: '$s' comes too early"; R=1; }; L=$N
done
[ $R = 0 ] && echo "all ok" || echo FAILED; exit $R
