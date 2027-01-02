from pathlib import Path
import sys
r=Path(sys.argv[1]);s=(r/'kexts/XeGfxIntelFB/intelfb.cpp').read_text()
a=(r/'kexts/XeGfxAccel/accel/nvrm-accel.cpp').read_text()
b=s[s.index('static void hdmiBootFire'):s.index('void hdmiBootStart')]
assert 'hdmiHardwareIdle()' in b and 'XeHdmiHpdIrq::protect(io)' in b
assert b.index('XeHdmiHpdIrq::protect(io)')<b.index('if(!f->fHdmiBootWant)')
assert 'hdmiActivate(' not in b and 'hdmiReadLocked' in b
assert 'fHdmiBootWant&&' not in s[s.index('void hdmiBootStart'):s.index('uint32_t fHdmiPrepareStep')]
assert 'if(!fHdmiProfile||!fPowerLock||fHdmiBootCall)return;' in s
assert 'fHdmiEverActive=true;fHdmiFb->setOnline(true)' in s
assert 'preserveInitialWsSleep(fHdmiBootWant' in s and 'fHdmiPmWakePending=false' in s
assert s.index('fn->isEqualTo("xgModeSize")')<s.index('fn->isEqualTo("xgHDMIPrepare")')
assert 'hdmiCommandInternal(3,true)' not in a
print("PR boot integration: opt-in IRQ protection, real EDID only, no auto activation, gate before prepare; initial offline WSAA grace, terminal active sleep.")
