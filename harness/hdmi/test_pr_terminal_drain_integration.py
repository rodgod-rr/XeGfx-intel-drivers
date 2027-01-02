from pathlib import Path
import sys
r=Path(sys.argv[1]);f=(r/'kexts/XeGfxIntelFB/intelfb.cpp').read_text(); n=(r/'kexts/XeGfxIntelFB/xefb_hdmi_native.h').read_text(); a=(r/'kexts/XeGfxAccel/accel/nvrm-accel.cpp').read_text()
stop=f[f.index("bool hdmiStopLocked()"):f.index("void hdmiTransition(")]
assert stop.index("setOnline(false,terminal)") < stop.index("XeMirror::finish")
assert "terminalEligible" in stop
assert "if(retiringOffline())return kIOReturnOffline;" in n
assert "on&&fEdidLen&&!already" in n
assert "if(ord&&!old&&retiringOffline()&&!__atomic_exchange_n(&fWakeDrainUsed,1u" in n
assert "XeHdmiDrain::vbl(on,retiring,f->fStopping,f->fVbl.enabled" in n
p=a[a.index("IOReturn NVDisplayPipe::performTransaction("):a.index("static int nvacceliop_sysctl")]
assert p.count("XeHdmiDrain::drop(head,")==2
assert p.index("XeHdmiDrain::drop(head,") < p.index("txn->getPlaneIOSurface")
assert "gHdmiOfflineDrops" in p
print("Terminal drain integration: latched offline receipt, bounded wake tail, no new copies, no rearm; before hardware handback.")
