/* SPDX-License-Identifier: MIT */
/*
 * The integrated GPU's PCI function in D3hot during a system sleep, as i915_drm_suspend_late leaves it. macOS does the
 * write itself (IOPCIFamily, setPCIPowerState), after everything below the device in the power tree has gone down and
 * with the device back in D0 before any of it comes up; it only has to be asked, with enablePCIPowerManagement().
 *
 * Two kexts sit below the device and neither knows about the other: XeGfx takes the GPU down, XeGfxIntelFB the display.
 * Each says on the device that its half is down, and whoever finds the other half down already asks for D3. A half that
 * could not go down says nothing, and the device then stays in D0 as before. The answers are booleans of libkern, which
 * are never freed, and setProperty/getProperty take the registry's lock, so two threads cannot miss each other.
 */
#ifndef XG_D3_H
#define XG_D3_H

#define XG_D3_GPU	"XeGfxGpuDown"		/* XeGfx: down, and D3 is wanted (xegfxpm=2) */
#define XG_D3_SCREEN	"XeGfxScreenDown"	/* XeGfxIntelFB: panel off and display core in DC9, without an error */
#define XG_D3_ASKED	"XeGfxD3Asked"

/* true: this call asked for D3 */
template <class Dev> static inline bool
xgD3Down(Dev *pci, const char *mine, const char *other)
{
	if (!pci)
		return false;
	pci->setProperty(mine, kOSBooleanTrue);
	if (pci->getProperty(other) != kOSBooleanTrue)
		return false;
	if (pci->enablePCIPowerManagement(kPCIPMCSPowerStateD3) != kIOReturnSuccess)
		return false;
	pci->setProperty(XG_D3_ASKED, kOSBooleanTrue);
	return true;
}

/* first thing on the way up. The device is in D0 again; what is taken back is the request for the next sleep */
template <class Dev> static inline bool
xgD3Up(Dev *pci, const char *mine)
{
	if (!pci)
		return false;
	if (pci->getProperty(mine) == kOSBooleanTrue)
		pci->setProperty(mine, kOSBooleanFalse);
	if (pci->getProperty(XG_D3_ASKED) != kOSBooleanTrue)
		return false;
	pci->enablePCIPowerManagement(kPCIPMCSPowerStateD0);
	pci->setProperty(XG_D3_ASKED, kOSBooleanFalse);
	return true;
}

#endif
