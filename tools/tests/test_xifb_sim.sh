#!/bin/bash
# The whole of XeGfxIntelFB, run as an ordinary program on seven simulated laptops and a small PC (display 12 and 13, with their own registers and
# panels), through what macOS does with it: start, cursor and flips, every mode, brightness, the panel off and on, display sleep, a
# sleep that keeps the power, a dark wake, S3 with the power cut. After each step there must be a picture on the panel, nothing the
# hardware forbids, and the settings as before. Then bugs we had are put back one by one, and each must be noticed.
#   tools/tests/test_xifb_sim.sh            all of it
#   tools/tests/test_xifb_sim.sh <machine> <scenario> [-v] [boot-arg=value ...]     one run, to look into (KEXT=<folder>: another version of the kext)
cd "$(dirname "$0")/../.." || exit 1
K=${KEXT:-kexts/XeGfxIntelFB}; S=tools/tests/host/fbsim; T=$(mktemp -d "${TMPDIR:-/tmp}/xifbsim.XXXXXX") || exit 1; trap 'rm -rf "$T"' EXIT
# macOS's kernel headers, empty: kernel.h has what the kext uses of them
for h in IOKit/{IOBufferMemoryDescriptor,IODeviceTreeSupport,IOLib,IOLocks,IORegistryEntry,IOService}.h IOKit/acpi/IOACPIPlatformDevice.h IOKit/ndrvsupport/IONDRVFramebuffer.h IOKit/graphics/IOFramebuffer.h IOKit/{IOWorkLoop,IOMessage,IOTimerEventSource}.h IOKit/pci/IOPCIDevice.h \
         kern/{clock,thread_call}.h libkern/c++/{OSData,OSString}.h libkern/libkern.h mach/kmod.h pexpert/pexpert.h; do
    mkdir -p "$T/inc/$(dirname "$h")"; echo '#pragma once' > "$T/inc/$h"
done
# the four functions through which the kext reaches the registers; nothing else is changed
cat > "$T/regs.sed" <<'S'
s/^(static uint32_t xr\(uint32_t o\)) \{ .*\}$/\1 { return hwRead(o); }/
s/^(static void xw\(uint32_t o, uint32_t v\)) \{ .*\}$/\1 { hwWrite(o, v); }/
s/^(    uint32_t rd\(uint32_t o\)) \{ .*\}$/\1 { return hwRead(o); }/
s/^(    void wr\(uint32_t o, uint32_t v\)) \{ .*\}$/\1 { hwWrite(o, v); }/
S
build() {                                                              # build <folder> <sed or nothing> <flags>
    mkdir -p "$1"; cp "$K"/*.h "$1/"; sed -E -f "$T/regs.sed" "$K/intelfb.cpp" > "$1/intelfb.sim.cpp"
    [ "$(diff "$K/intelfb.cpp" "$1/intelfb.sim.cpp" | grep -c '^>')" = 4 ] || { echo "the register functions of intelfb.cpp are not where they were"; return 1; }
    if [ -n "$2" ]; then
        cat "$1"/intelfb.sim.cpp "$1"/*.h > "$1/was"
        for f in "$1"/intelfb.sim.cpp "$1"/*.h; do sed -E "$2" "$f" > "$1/x" && mv "$1/x" "$f"; done
        cat "$1"/intelfb.sim.cpp "$1"/*.h | cmp -s - "$1/was" && { echo "the mistake changes nothing"; return 1; }
    fi
    /usr/bin/clang++ -std=c++17 -O1 -g $3 -w -DMODULE_VERSION='"sim"' -I "$1" -I "$T/inc" -I "$S" -I "$K" -I "$K/dmc" -o "$1/sim" "$S/sim.cpp" > "$1/log" 2>&1 ||
        { echo "does not build: $(grep -m1 error "$1/log")"; return 1; }
}
run() { perl -e 'alarm 90; exec @ARGV or die' "$@"; }
build "$T/main" "" "-fsanitize=address,undefined -fno-sanitize-recover=undefined" || exit 1
if [ $# -gt 0 ]; then run "$T/main/sim" "$@"; exit; fi

P=xeintelfbpower; ALL=$P=0x38000; bad=0; N=0
# as many at once as there are processors, two left for the rest; each is a process of its own
CPU=$(sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 4); [ "$CPU" -gt 4 ] && CPU=$((CPU - 2))
slot() { while [ "$(jobs -rp | wc -l)" -ge "$CPU" ]; do sleep 0.05; done; }
one() { run "$T/main/sim" "${@:2}" > "$T/o.$1" 2>&1 || echo "${*:2}" > "$T/o.$1.bad"; }
go() { slot; one $N "$@" & N=$((N + 1)); }
for m in g15 xps9320 lat7430 legion46a6 aspire46a6 lat3450 yoga46a6; do
    for c in start modes light panel sleep end; do go $m $c; done
    for v in 0x8000 0x18000 0x38000; do for c in sleep light; do go $m $c $P=$v; done; done
    go $m start +nolatency=1; go $m s3 $ALL; go $m modes $ALL +modesleep=3; go $m modes $ALL +modesleep=2; go $m modes $P=0x8000 +modesleep=1
    # panels other people met: one that wants the training in one message (46), one that trains only the second time it gets power, and all at once
    go $m panel +onewrite=1; go $m sleep $ALL +flaky=1; go $m s3 $ALL +flaky=1 +onewrite=1 +forgets=1 +remux=1 +slow=300
    # what a panel may hold the driver to once it was off (60): one at a time, then together
    for o in entry pair table tps4 armed name kept; do go $m panel +$o=1; done; go $m sleep $ALL +table=1 +tps4=1; go $m s3 $ALL +entry=1 +pair=1 +onewrite=1; go $m s3 $ALL +armed=1 +name=1; go $m sleep $ALL +armed=1 +kept=1
    go $m sleep $ALL +dsc=1                                              # a firmware that compresses the picture: the panel is never turned off
done
# a small PC with a monitor on DisplayPort, on each of its ports (issue 42): switched off and on, one that answers in standby, a compressed picture
for m in nuc-usbc nuc-minidp nuc-hdmi; do
    for c in start modes monitor "monitor +standby=1" "monitor +dsc=1" "monitor +onewrite=1" sleep end "start xeintelfbext=0" "modes xeintelfbext=0" "sleep $ALL"; do go $m $c; done
done
# this project's own laptop, as it runs: self refresh, DC6, DC9, 4K scaled down
G=$P=0x3d019
for c in sleep light s3 panel "modes xeintelfbhidpi=1" "modes xeintelfbhidpi=1 +modesleep=2" "modes +modesleep=1" "sleep -xefbsleep xeintelfbhidpi=1" "sleep +flaky=1" "sleep +dsc=1"; do go g15 $c $G; done
V=$G; go g15 vblank $V; go g15 sleep $G xeintelfbvblrest=0 xeintelfbvblclock=0; for c in sleep s3 "modes xeintelfbhidpi=1"; do go g15 $c $V; done   # the time of the vblank after self refresh
# the length of a frame from the clock measured at the start: spread links, a display clock with a wrong divider, and what must leave the EDID's
C=; for m in g15 xps9320 lat7430 legion46a6 aspire46a6 lat3450 yoga46a6; do for f in 0 123 -2400 2400; do go $m clock $C +fast=$f; done; go $m clock +fast=123; go $m start $C +fast=123; done
go g15 clock $C +fast=123 +dispfast=41667; go g15 clock $C +fast=123 +dispfast=-3000; go g15 clock $C +fast=8000 +lost=1; go g15 clock $C +fast=123 +nostamp=1 +lost=1
for c in sleep s3 vblank "modes xeintelfbhidpi=1"; do go g15 $c $G $C +fast=123; done
# a panel that forgets who sets its brightness (issue 43), given it back, and the same one driven over AUX from the start
for m in g15 xps9320 legion46a6; do for a in "" xeintelfbaux=9; do for c in "sleep $ALL" "light $P=0x8000" "s3 $ALL" panel; do go $m $c +forgets=1 $a; done; done; done
go xps9320 sleep $ALL +remux=1; for m in g15 legion46a6; do go $m sleep $ALL +slow=700; done    # a mux chip that has to see the rates again; a panel slow to answer
for m in g15 xps9320; do go $m light $P=0x8000 +pwm2=1; go $m s3 $ALL +pwm2=1; done             # the backlight on the second PWM
wait
for b in "$T"/o.*.bad; do [ -e "$b" ] || continue; bad=$((bad + 1)); echo "FAIL $(cat "$b")"; head -4 "${b%.bad}"; done
echo "$((N - bad)) of $N runs without a fault"
# a panel that does not get symbol lock (issue 46): dark, and the log says what the panel, the port and the PHY show
run "$T/main/sim" legion46a6 panel +nolock=1 -v > "$T/why" 2>&1
if grep -q 'training FAILED (cr 0 eq 6, lanes 33 33' "$T/why" && grep -q 'why: panel now 100=14 101=84 102=2[23]' "$T/why" && grep -q 'why: now (with the picture).* 60540=' "$T/why" &&
   grep -q 'why: panel can 000=' "$T/why" && grep -q 'why: lanes 33 33 align 80, 20 ms later 33 33 align 80' "$T/why" && ! grep -qiE 'sanitizer|runtime error' "$T/why"; then echo "ok   a link that does not train is explained in the log"
else echo "FAIL a link that does not train is not explained"; grep -E 'why|training|error' "$T/why" | head -5; bad=$((bad + 1)); fi

plant() {                                                              # plant <name> <sed> <machine> <scenario> [args]: must be noticed
    local n=$1 e=$2 d="$T/p.$1" w; shift 2
    w=$(build "$d" "$e" "") || { echo "FAIL $n: $w"; touch "$d.bad"; return; }
    run "$d/sim" "$@" > "$d/out" 2>&1; [ $? = 1 ] && echo "ok   caught: $n:$(head -1 "$d/out" | cut -c1-120)" || { echo "FAIL not caught: $n"; touch "$d.bad"; }
}
slot; plant cmtg-left-on 's/if \(const uint32_t c2 = xifbCmtgLeave\(io\)\)/if (const uint32_t c2 = 0)/' xps9320 s3 $ALL &                         # issue 39
slot; plant coding-read-back 's/code\[2\] = \{ fPnlDpcd\[2\], 1 \}/code[2] = { fPnlDpcd[2], fPnlDpcd[3] }/' legion46a6 panel &                                    # 46
slot; plant level-asleep 's/blLevel\(fBlDark \? fBlSaved\[2\] : fPanelOff \? fPnl\.blduty : blNow\(\)\)/blLevel(blNow())/' xps9320 light $P=0x8000 &   # 41
slot; plant level-raised 's/if \(fBlPeriod && !fMux\.moved\) blKeep\(\);//' g15 end &                                                                       # 41
slot; plant tiles-on-13 's/return isDisplay12\(\) && !isMtl\(\);/return true;/' xps9320 start &
slot; plant dark-wake 's/if \(!d\.owed\) for/for/' xps9320 sleep $ALL &                                                                         # 17
slot; plant nothing-given-back 's/gRestore = 47/gRestore = 0/' xps9320 s3 $ALL &                                                         # 15
slot; plant scaler 's/xifbScalerRestore\(lost, s\.sc\)/0u/' g15 modes +modesleep=2 $ALL &                                                       # 6
slot; plant bus-credits 's/gRestore & 8 \?/false ?/' g15 sleep $ALL &
slot; plant power-cycle-delay 's/if \(off < 500\) IOSleep\(500 - off\);//' xps9320 sleep $P=0x8000 &
slot; plant aux-in-dc6 's/if \(fPower & XIFB_PW_DC\) dcSet\(0\); +\/\/ out of DC5.*$//' g15 sleep $G &
slot; plant pll-choice 's/if \(\(rd\(0x164280\) & 3u\) != s\.dpll\).*$//' lat7430 s3 $ALL &
slot; plant cursor 's/const bool cur = \(gRestore/const bool cur = cut \&\& (gRestore/' legion46a6 sleep $ALL &
slot; plant cursor-short 's/xifbWmReg\(s\) : /0x80018010u : /' aspire46a6 start &                                                                  # 50
slot; plant cursor-share 's/^( +)curShare\(\);$/\1;/' legion46a6 start +nolatency=1 &                                                                         # 50
slot; plant own-recovery 's/recoveryOff\("from the start"\);//' aspire46a6 start &                                                             # 50
slot; plant own-recovery-s3 's/recoveryOff\("(before|again)[^"]*"\);//; s/0x7002c, 0x70028, 0x70038, 0x7003c, +\/\//0x7002c, 0x70028, 0x7003c, \/\//' aspire46a6 s3 $ALL &
slot; plant wells-at-once 's/for \(unsigned i = 4; i > 0; i--\) \{/for (unsigned i = 0; i > 0; i--) {/' g15 sleep $ALL &
slot; plant no-training 's/return linkTrain\(\);/return true;/' g15 panel &
slot; plant panel-forgets 's/gRestore = 47/gRestore = 15/' g15 sleep $P=0x8000 +forgets=1 &                                                        # 43
slot; plant pwm-period 's/xifbPwmRestore\(lost, fSeqKept, fBlCtl\)/0u/' xps9320 s3 $ALL &
slot; plant no-backlight 's/wr\(0xc7204, rd\(0xc7204\) \| 4u\);$/;/' xps9320 sleep $P=0x8000 &
slot; plant levels-apart 's/(msg\[0\] = tps == 4 .*; xifbDpcdPut\(0x102, msg, )1 \+ \(int\)lanes/\11/' legion46a6 panel +onewrite=1 &   # 46
slot; plant entry-not-back 's/&& now != fPnlDpcd\[4\]/\&\& false/' legion46a6 panel +entry=1 &                                                        # 60
slot; plant rate-alone 's/xifbDpcdPut\(0x100, two, 2\); \}$/xifbDpcdPut(0x100, two, 1); xifbDpcdPut(0x101, two + 1, 1); }/' g15 panel +pair=1 &             # 60
slot; plant same-again 's/sinkTrain\(how\)/sinkTrain(0)/' aspire46a6 panel +table=1 &                                                            # 60
slot; plant entry-ignored 's/two\[2\] = \{ 0, fPnlDpcd\[1\] \}; if \(old\)/two[2] = { 0, fPnlDpcd[1] }; if (false)/' g15 panel +table=1 &                 # 60
slot; plant no-tps4 's/fTps4 = rev >= 0x14.*$/fTps4 = false;/' legion46a6 panel +tps4=1 &                                                            # 60
slot; plant tps4-plain 's/tps == 4 \? 7 :/tps == 4 ? 0x27 :/' legion46a6 panel +tps4=1 &                                                            # 60
slot; plant lanes-not-armed 's/if \(lanes\) xifbLanesAgain\(io, fWhy\);/;/' aspire46a6 panel +armed=1 &                                                # 60
slot; plant lanes-stay-armed 's/h\.wr\(0x162694, h\.rd\(0x162894\) \& ~\(1u << 31\)\);/;/' g15 panel +armed=1 &                                     # 60
slot; plant no-name 's/how == 1 \&\& !fExt\.port \&\& xifbSourceName/false \&\& xifbSourceName/' legion46a6 panel +name=1 &                                  # 60
slot; plant kept-not-given 's/xifbSinkGive\(io, fSinkKept, true\)/xifbSinkGive(io, fSinkKept, false)/' xps9320 panel +kept=1 &                         # 60
slot; plant no-last-try 's/fPanelSink \? 2u : 1u/1u/' legion46a6 panel +kept=1 &                                                                     # 60
slot; plant one-try 's/!trained && !fMux\.foreign && how <=/false \&\& how <=/' g15 sleep $ALL +flaky=1 &
slot; plant rates-not-read 's/xifbDpcdGet\(0x010, rates, 16\);//;s/\(edp >= 3 \|\| own\) \&\&/edp >= 3 \&\&/;s/fPanelSink \? 2u : 1u/1u/' xps9320 sleep $ALL +remux=1 &
slot; plant compressed-off 's/return !fDsc \&\& /return /' legion46a6 sleep $ALL +dsc=1 &
slot; plant vblank-old 's/&gVblRest, sizeof gVblRest\);/\&gVblRest, sizeof gVblRest); gVblRest = 0;/' g15 vblank $V &
slot; plant clock-not-held 's/ \* disp \/ mac;/;/' g15 clock $C +fast=123 +dispfast=41667 &
slot; plant clock-not-given 's/d\.maxPixelClock = frameClock\(\)/d.maxPixelClock = fT[NVK5_T_PCLK]/' g15 clock $C +fast=123 &
slot; plant clock-no-limit 's/return off > nominal \/ 200 \? nominal : /return /' g15 clock $C +fast=8000 +lost=1 &
slot; plant vblank-first-frame 's/second = alone \&\& !rest/second = rest/' g15 vblank $V &
slot; plant vblank-film 's/frame \* \(2 \* idle - 1\)/frame/' g15 vblank $V &
slot; plant ext-aux-a 's/gAux = xifbAuxOf\(port\);//' nuc-usbc monitor &                                                                      # 42
slot; plant ext-no-watch 's/if \(fExtCall\) extArm\(\);//' nuc-usbc monitor &                                                                 # 42
slot; plant ext-port-a 's/fDdi = xifbDdiOf\(port\);//' nuc-minidp monitor +standby=1 &                                                          # 42
slot; plant ext-converter 's/if \(ok \&\& !\(away \&\& branch\)\)/if (ok)/' nuc-hdmi monitor &                                                  # 42
slot; plant ext-awake-only 's/if \(me->fPwrState > 0( \&\&|\))/if (me->fPwrState == 2\1/' nuc-hdmi monitor &                                     # 42
slot; plant ext-fec-left 's/fPnl\.tp \&= ~fec; wr\(0x60540, rd\(0x60540\) \& ~fec\);//' nuc-usbc monitor &                                       # 42
slot; plant ext-fec-missing 's/if \(fDsc\) wr\(0x60540, tp \| fec\);//' nuc-usbc monitor +dsc=1 &                                                # 42
slot; plant ext-port-cleared 's/^( +)portOff\(\); fPnl\.tp|fPnl\.tp \|= rd\(0x60540\) \& fec; portOff\(\);/wr(0x60400, rd(0x60400) \& ~(15u << 27)); portOff();/' nuc-usbc monitor &   # 42: its owner's first try
slot; plant ext-hammer 's/pause = 4;/pause = 0;/' nuc-usbc monitor &                                                                      # 42
slot; plant impatient 's/ \? 300 : 800;/ ? 300 : 300;/' g15 sleep $ALL +slow=700 &
wait
ls "$T"/p.*.bad > /dev/null 2>&1 && bad=$((bad + 1))
[ $bad = 0 ] && echo "all ok" || { echo FAILED; exit 1; }
