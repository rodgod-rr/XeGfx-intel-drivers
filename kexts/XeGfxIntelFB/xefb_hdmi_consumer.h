// SPDX-License-Identifier: BSD-2-Clause
#pragma once
#include <IOKit/IOService.h>
#include <libkern/c++/OSSymbol.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSBoolean.h>
#include "xefb_hdmi_present.h"
namespace XeHdmiConsumer {
inline IOReturn call(IOService *parent,const char *name,void *arg) {
    if(!parent||parent->isInactive()||!parent->metaCast("XeGfxIntelFramebuffer"))
        return kIOReturnNotAttached;
    const auto *sym=OSSymbol::withCString(name);
    if(!sym)return kIOReturnNoMemory;
    const auto r=parent->callPlatformFunction(sym,false,arg,nullptr,nullptr,nullptr);
    sym->release();return r;
}
inline uint64_t number(IOService *s,const char *key,uint64_t missing=0) {
    OSObject *o=s?s->copyProperty(key):nullptr;
    auto *n=OSDynamicCast(OSNumber,o);
    const uint64_t value=n?n->unsigned64BitValue():missing;
    if(o)o->release();return value;
}
inline bool sameGroup(IOService *panel,IOService *hdmi,IOService *pci) {
    if(!panel||!hdmi||!pci||panel==hdmi||panel->isInactive()||hdmi->isInactive()||!pci->metaCast("IOPCIDevice"))return false;
    auto *nub=hdmi->getProvider();
    return XeHdmiPresent::group(panel->metaCast("XeGfxIntelFramebuffer")!=nullptr,
        hdmi->metaCast("XeGfxIntelHDMIFramebuffer")!=nullptr,nub&&nub->metaCast("XeGfxHDMIPortNub"),
        nub&&panel->getProvider()==pci&&nub->getProvider()==pci,
        hdmi->getProperty("XeFBHDMINative")==kOSBooleanTrue,
        number(panel,"IOFBDependentID"),number(hdmi,"IOFBDependentID"),
        (unsigned)number(hdmi,"IOFBDependentIndex",UINT32_MAX));
}
inline IOService *get(IOService *panel,IOService *pci) {
    IOService *child=nullptr;
    if(call(panel,"xgHDMIGetPrepared",&child)!=kIOReturnSuccess)return nullptr;
    if(sameGroup(panel,child,pci))return child; // retained
    if(child)child->release();return nullptr;
}
}
