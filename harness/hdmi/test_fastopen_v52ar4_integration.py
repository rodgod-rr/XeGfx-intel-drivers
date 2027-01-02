#!/usr/bin/env python3
from pathlib import Path
import sys
s=(Path(sys.argv[1])/'shim/src/xnu/xg_kext.cpp').read_text()
def span(a,b):
 i=s.index(a);return s[i:s.index(b,i+len(a))]
w=span('xg_boot_wait_fb_open(void)','static bool\nxg_boot_publish_display_services')
assert 'PE_parse_boot_argn("xeintelfbhdmi"' in w and 'PE_parse_boot_argn("xeintelfbhdmiboot"' in w
assert 'if (fb && fastHdmi)' in w and 'while (!open && XgHdmiBootPoll::fast' in w
assert w.count('copyProperty("IOFBUIScale")')==2 and w.count('OSSafeReleaseNULL(p)')==2
assert 'if (!open) IOSleep(XgHdmiBootPoll::FastSleepMs)' in w
assert 'if (!open) slowStart=XgHdmiBootPoll::slowPollsUsed(fastWindow)' in w and 'for (int i = slowStart;' in w
assert 'IOSleep(100)' in w and 'return open;' in w
assert 'sysctlbyname' not in w and 'runAction' not in w
run=span('XeGfxBoot::run(void *self','IOLog("XeGfx: boot: %s')
assert run.index('adjustBusy(-1)')<run.index('xg_boot_wait_fb_open()')<run.index('xg_boot_arm_display()')
print('V52A-R4: same open property/arm and IOKit release order, bounded opt-in fast wait, unchanged slow fallback, no new hardware/register path.')
