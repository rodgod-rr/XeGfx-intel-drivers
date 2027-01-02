#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
from pathlib import Path
import sys
r=Path(sys.argv[1]) if len(sys.argv)>1 else Path(__file__).resolve().parents[2]
d=r/'kexts/XeGfxIntelFB'
s=(d/'intelfb.cpp').read_text()
n=(d/'xefb_hdmi_native.h').read_text()
pipe=(d/'xefb_hdmi_pipe.h').read_text()
def span(a,b):
    i=s.index(a);return s[i:s.index(b,i+len(a))]
start=span('bool start(IOService *provider) override','void stop(IOService *provider) override')
assert start.index('PE_parse_boot_argn("xeintelfbhdmi"')<start.index('fHdmiProfile=XeHdmiProfile::admitted')<start.index('powerStart();')
assert 'if(fHdmiWant&&fR)fHdmiRoute=hdmiVbt' in start and 'if(!fHdmiProfile)hidpiSetup()' in start
assert 'hdmiPrepare(' not in start and 'hdmiActivate(' not in start
assert 'if(fHdmiProfile){sysctl_register_oid(&sysctl__debug_xefb_hdmi_probe)' in s
power=span('IOReturn powerSet(uint32_t v)','// ---- PSR1')
assert power.index('XeHdmiPower::decide')<power.index('dcSet(0)')
q=span('IOReturn powerBody(', 'private:')
assert q.index('hdmiTransition(true,false)')<q.index('IONDRVFramebuffer::setPowerState')<q.index('hdmiTransition(false,false)')
q=span('void systemWillShutdown(', 'IOReturn powerBody(')
assert q.index('hdmiQuiesce()')<q.index('IONDRVFramebuffer::')
stop=span('void stop(IOService *provider) override','bool hasDDCConnect')
assert stop.index('hdmiStopLocked()')<stop.index('IOLockUnlock(fPowerLock)')<stop.index('terminate()')<stop.index('IONDRVFramebuffer::stop')
stop2=span('bool hdmiStopLocked()', 'void hdmiQuiesce()')
assert stop2.index('setOnline(false,terminal)')<stop2.index('XeMirror::finish')<stop2.index('hdmiMoveDdb')<stop2.index('scanoutHold(false')
assert 'hdmiReleaseUnpublished' not in stop2
assert 'if(fHdmiPublished)return false;' in s
prepare=span('IOReturn hdmiPrepare(', 'IOReturn hdmiActivate(')
assert prepare.index('hdmiReadLocked')<prepare.index('hdmiAllocate()')<prepare.index('fHdmiPublished=true')<prepare.index('IOLockUnlock(fPowerLock);\n        nub->setName')<prepare.index('fb->registerService()')
assert 'setOnline(true)' not in prepare
act=span('IOReturn hdmiActivate(', 'static IOReturn hdmiSetMode(')
assert act.index('IOAccelIndex')<act.index('hdmiReadLocked')<act.index('hdmiMoveDdb')<act.index('XeMirror::begin')<act.index('hdmiLatchPinned')<act.index('setOnline(true)')
assert 'sameEdid(fresh,n)' in act and 'rgbQuantRangeSelectable(fresh,n)' in act
assert 'n>sizeof fEdid' in n and 'block<=fEdidLen/128' in n
assert 'NVRM_VRAM_FN_SCANOUT' in n
for prohibited in ['xgDellHDMIBStream','xgDellHDMIBFirstFlip','XeHandoff','fAudioPublished','fDellAudio','local.xegfx.v48b']:
    assert prohibited not in n and prohibited not in s and prohibited not in pipe
assert 'case kConnectionEnableAudio:*v=0' in n
assert 'xefb_hdmi_clock.h' not in pipe
assert 'uint8_t fEdid[256]; int fEdidLen' in s # primary remains unchanged
identity=span('bool hdmiControllerIdentity(', 'bool hdmiPublicationAllowed()')
assert 'pci->getRegistryEntryID()' in identity and 'XeHdmiPresent::primaryIdentity' in identity
assert start.index('fHdmiProfile=XeHdmiProfile::admitted')<start.index('if(fHdmiProfile&&!hdmiControllerIdentity')<start.index('IONDRVFramebuffer::start(provider)')
queue=span('IOReturn hdmiPrepare(IOService **out)', 'IOReturn hdmiPrepareWorker(')
assert 'thread_call_enter(fHdmiPrepareCall)' in queue and '==100)return hdmiGetPrepared(out);' in queue
assert 'hdmiReadLocked' not in queue and 'hdmiAllocate()' not in queue
assert 'if(gates)' in prepare and prepare.index('if(gates)')<prepare.index('hdmiReadLocked')
assert 'transitionNeedsStop(fHdmiMemory!=nullptr,fHdmiPublished)' in s
assert 'if(!publishing&&fHdmiFb' in stop and 'if(!publishing&&fHdmiNub' in stop
assert 'XeHdmiReview::retire(fbAttached,started,fb->isInactive())' in prepare and 'fb->detach(nub)' in prepare
diag=span('int XeGfxIntelFramebuffer::hdmiPrepareProgressCtl(', 'int XeGfxIntelFramebuffer::hdmiBootInfoCtl(')
assert 'fHdmiPrepareGates' in diag and 'IOLockLock' not in diag and 'CTLFLAG_RD' in diag

print("PR2 integration: explicit opt-in, power reservation, separate opt-in early publication, real AGDC admission, safe handback before sleep/stop, no custom accelerator/audio ABI, no diagnostic clock file.")

assert 'XeHdmiReview::pmExplicitOff(pmExplicit,pm)' in start
assert 'XeHdmiReview::pmWake(r,kIOPMAckImplied)' in s and 'hdmiRefreshPmGateLocked' in s
assert 'XeHdmiReview::wsComplete(hdmiWsAction,r,kIOReturnUnsupported)' in s
assert 'XeHdmiReview::retryPrepare' in prepare
assert prepare.index('XeHdmiReview::retire(fbAttached,started,fb->isInactive())')<prepare.index('fb->terminate(0)')
assert act.index('XeHdmiReview::clearUnderrun')<act.index('hdmiMoveDdb')

startup=n[n.index("IOReturn setStartupDisplayMode("):n.index("IOItemCount getConnectionCount(")]
assert "setDisplayMode(" not in startup and "startupModeAllowed(d,validMode(m))" in startup
power_body=s[s.index("IOReturn powerBody("):s.index("IOReturn powerBody(")+200]
assert power_body.split("{",1)[1].lstrip().startswith("if(ord<2&&fPwrState==2)hdmiTransition(true,false);")
assert "HDMI opt-in refused: requires explicit xegfxpm=0" in start
