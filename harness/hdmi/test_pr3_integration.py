#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
from pathlib import Path
import sys
r=Path(sys.argv[1] if len(sys.argv)>1 else '.')
a=(r/'kexts/XeGfxAccel/accel/nvrm-accel.cpp').read_text()
g=(r/'kexts/XeGfxAGDC/nvrm-agdc.cpp').read_text()
f=(r/'kexts/XeGfxIntelFB/intelfb.cpp').read_text()
n=(r/'kexts/XeGfxIntelFB/xefb_hdmi_native.h').read_text()
c=(r/'kexts/XeGfxIntelFB/xefb_hdmi_consumer.h').read_text()
assert 'PE_parse_boot_argn("xeintelfbhdmi",&hdmi,sizeof hdmi)&&hdmi==1' in a and 'PE_parse_boot_argn("xeintelfbhdmi",&hdmi,sizeof hdmi)&&hdmi==1' in g
stage=a[a.index('int hdmiCommand('):a.index('// XeGfxIntelFB 0.13')]
assert stage.index('XeHdmiPresent::can')<stage.index('"xgHDMIPrepare"')<stage.index('hdmiBindGated')<stage.index('"xgHDMIActivate"')
assert 'panel!=fFB' in stage and 'OSCompareAndSwapPtr(nullptr,child' in stage and 'familyHasPipeFor(fb)' in stage
assert 'IOAccelIndex' in stage and 'getProperty("IOAccelTypes")' in stage
assert 'if(i==3&&!hdmiOnly)continue;' in a
assert 'ret != kIOReturnSuccess && fb==fFB && !fb->metaCast("XeGfxIntelHDMIFramebuffer")' in a
assert 'if(head==3&&!a->hdmiTarget(r))return nullptr;' in a
copy=a[a.index('// The second head owns an independent'):a.index('nvAccelIopHome(fb, head);',a.index('// The second head owns an independent'))]
assert 'XeHdmiPresent::plan' in copy and 'w*4u' in copy and 'sfence' in copy
assert 'nvAccelIopFlip' not in copy and 'nvXeFlip' not in copy and 'head!=3 &&' in a
for field in ('XeGfxIntelFramebuffer','XeGfxIntelHDMIFramebuffer','XeGfxHDMIPortNub','IOFBDependentID','IOFBDependentIndex'):
    assert field in c
assert 'nub->getProvider()==pci' in c
assert 'tab[1]=XeHdmiConsumer::get(tab[0],pci)' in g
assert 'c->framebuffer[0]==fFB' in g and 'guard.unlock();' in g
assert g.index('guard.unlock();')<g.index('"xgHDMIReportAGDC"')
assert '!fHdmiRegistered||!fHdmiAgdcReported' in f
assert 'retireBoot();fHdmiFb->setOnline(false,terminal)' in f and 'if(on)retireBoot();' in n
assert 'setProperty("IOAccelIndex"' not in a+g+f+n
assert 'setProperty("IOAccelTypes"' not in a+g+f+n
assert '"xgHDMIStop",fFBs[3]' in a
assert 'xgDellHDMIBStream' not in a+g+f
print('PR3 integration: opt-in manual lifecycle, exact child identity, real pipe and AGDC receipt, no primary fallback, bounded copy-only external presentation, stop before teardown.')

assert "XeHdmiPresent::canUntile" in copy and "nvXeUntileRows" in copy
assert copy.index("XeHdmiPresent::plan")<copy.index("XeHdmiPresent::canUntile")<copy.index("nvXeUntileRows")
assert "XeHdmiPresent::visibleTileSpans" in a
