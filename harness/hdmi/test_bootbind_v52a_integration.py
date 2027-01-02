#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
from pathlib import Path
import sys
a=(Path(sys.argv[1])/'kexts/XeGfxAccel/accel/nvrm-accel.cpp').read_text()
def span(x,y):
 i=a.index(x);return a[i:a.index(y,i+len(x))]
def order(part,*tokens):
 x=[part.index(t) for t in tokens];assert x==sorted(x),tokens
trigger=span('static void triggerFromSysctl(int how)', 'static void triggerLocked(')
order(trigger,'!wl->inGate()','XeHdmiConsumer::get','if(!prepared)','OSCompareAndSwap(0,1,&a->fHdmiBootArmBusy)','bool deferred=false','&deferred','if(deferred)','fHdmiBootBinding,true','hdmiCommandInternal(1,true)','hdmiCommandInternal(2,true)','fHdmiBootBinding,false','finishHdmiBootArmGated','OSCompareAndSwap(1,0,&a->fHdmiBootArmBusy)')
assert 'hdmiCommandInternal(3,true)' not in a
assert 'IOLockLock' not in trigger
assert 'deliverModeChange' not in span('static IOReturn finishHdmiBootArmGated(', 'static void triggerFromSysctl')
first=span('bool registerFramebufferLocked(int how','const OSSymbol *fSymAlloc')
order(first,'registerPendingLocked("sysctl")','XeHdmiBootBind::canDefer','deliverModeChange();','*deferArm=true;return true;','onCountGrewLocked()')
finish=span('static IOReturn finishHdmiBootArmGated(', 'static void triggerFromSysctl')
order(finish,'fHdmiClosing','IOLockLock','publishArmedLocked','IOLockUnlock')
command=span('int hdmiCommand(int v)', '// XeGfxIntelFB 0.13')
assert 'return hdmiCommandInternal(v,false)' in command
assert 'XeHdmiBootBind::commandAllowed' in command and 'bootBind?this:nullptr' in command
bind=span('static IOReturn hdmiBindGated(', 'int hdmiCommand(int v)')
assert 'boot==a' in bind and 'fHdmiBootBinding' in bind and 'sameGroup' in bind
order(bind,'hdmiTarget(q)','IOLockLock','registerPendingLocked("Xe HDMI bind",true)','IOLockUnlock')
diag=span('static int xeaccel_hdmi_bootbind_sysctl','static int xeaccel_hdmi_stage_sysctl')
assert 'CTLFLAG_RD' in diag and 'req->newptr)return EPERM' in diag
assert 'if(i==3&&!hdmiOnly)continue;' in a
print("V52A-R1: collect prepared child outside primary gate, register panel first, bind child in separate gate, always complete normal arm, no extra early activation; terminal/manual path retained.")
