#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
from pathlib import Path
import sys
a=(Path(sys.argv[1])/'kexts/XeGfxAccel/accel/nvrm-accel.cpp').read_text()
def span(x,y):
 i=a.index(x);return a[i:a.index(y,i+len(x))]
def order(part,*tokens):
 x=[part.index(t) for t in tokens];assert x==sorted(x),tokens
cb=span('static bool hdmiEarlyPublished','bool isHdmiPipe')
order(cb,'gNvAccelArmed','OSCompareAndSwap(0,1,&a->fHdmiBusy)','XeHdmiPresent::Idle','sameGroup','child->retain()','OSCompareAndSwapPtr(nullptr,child','child->release()','fHdmiEarlyCapture,1u','gNvHeadsPublished')
assert all(t not in cb for t in ['runAction','callPlatformFunction','XeHdmiConsumer::call','registerPendingLocked','IOSleep','IOLockLock','setProperty','hdmiCommandInternal'])
assert 'fFB=' not in cb and '__atomic_store_n(&a->fHdmiStage' not in cb
c=span('int hdmiCommandInternal(','// XeGfxIntelFB 0.13')
order(c,'fHdmiEarlyCapture','"xgHDMIPrepare"','sameGroup(panel,child','fb?fb!=child','child->release();__atomic_store_n(&fHdmiEarlyCapture,2u','XeHdmiPresent::Prepared')
assert 'if(i==3&&!hdmiOnly)continue;' in a
assert 'setProperty("IOAccelIndex"' not in a and 'setProperty("IOAccelTypes"' not in a
n=span('unsigned boot=0,native=0;\n            if(PE_parse_boot_argn','OSDictionary *fbm = nullptr;')
order(n,'xeintelfbhdmiboot','xeintelfbhdmi','gIOFirstPublishNotification','hdmiEarlyPublished')
assert 'fHdmiEarlyNote->remove()' in a
for name in ['init','validate','submit','perform']:
 assert 'xeaccel_hdmi_'+name+'_h3' in a
 assert 'sysctl_register_oid(&sysctl__debug_xeaccel_hdmi_'+name+'_h3)' in a
print('V52A-R2: opt-in first-publish capture, real identity, no gates/IO in notification, retained candidate reconciled, no automatic admission, read-only head diagnostics.')
