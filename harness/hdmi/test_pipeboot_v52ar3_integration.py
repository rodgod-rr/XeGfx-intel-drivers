#!/usr/bin/env python3
from pathlib import Path
import sys
a=(Path(sys.argv[1])/'kexts/XeGfxAccel/accel/nvrm-accel.cpp').read_text()
def span(x,y):
 i=a.index(x);return a[i:a.index(y,i+len(x))]
def order(s,*t):
 z=[s.index(x) for x in t];assert z==sorted(z),t
g=span('static IOReturn hdmiPipeModeGated','void hdmiPipeModeOnce')
order(g,'sameGroup','XeHdmiPipeBoot::eligible','hdmiTarget(q)','IOLockLock','n==2','isHdmiPipe','matches!=1','XeHdmiPipeBoot::decide','decision==XeHdmiPipeBoot::Running','pipe->displayModeWillChange','pipe->displayModeDidChange','XeHdmiPipeBoot::result','hdmiPipeModeMark')
assert 'fDM->display_mode' not in g and 'deliverModeChange' not in g and 'setProperty' not in g
assert '*(volatile' not in g # only reads private flags
o=span('void hdmiPipeModeOnce','// Explicit, boot-lifetime')
order(o,'xeintelfbhdmiboot','NotRun','XeHdmiBootBind::Bound','fHdmiEarlyCapture','hdmiPipeModeMark(XeHdmiPipeBoot::Running)','wl->inGate()','runAction','Refused')
s=span('int hdmiCommandInternal','// XeGfxIntelFB 0.13')
order(s,'"xgHDMIActivate"','XeHdmiPresent::Active,__ATOMIC_RELEASE','hdmiPipeModeOnce(fb)','return 0;\n    }')
assert 'sysctl_register_oid(&sysctl__debug_xeaccel_hdmi_pipemode)' in a
print('V52A-R3: one child-only paired family callback after actual activation, no broadcast/flag write, boot-only, terminal policy preserved.')
