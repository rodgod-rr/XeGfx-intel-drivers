// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Required Notice: Copyright (c) 2026 NullMoth Systems (https://nullmothsystems.com)
// Conservatively treated as derived from NMIntelFB because the archived history
// cannot establish independent authorship of matching IOKit stubs/signatures,
// scanout ABI usage and the VBL callback behavior. V51B was Claudevan Andrade’s
// earlier Dell-specific HDMI experiment, not an upstream version.
// Native external IOFramebuffer. Parent owns MMIO and pinned storage.
// No physical hotplug watcher, HDA, or custom flip interfaces in this contribution.
#pragma once
#include <IOKit/graphics/IOFramebuffer.h>
#include <IOKit/IORegistryEntry.h>
#include <libkern/c++/OSString.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOMessage.h>
#include <IOKit/IOTimerEventSource.h>
#include "xefb_hdmi_surface.h"
#include <mach/mach_time.h>
#include <kern/clock.h>
#include "xefb_hdmi_modes.h"
#include "xefb_hdmi_mode_catalog.h"
#include "xefb_hdmi_drain.h"
#include "xefb_hdmi_review.h"
#include "../XeGfxAGDC/nvrm-agdc-k5.h"
#include "../XeGfxAccel/nvrm_vram_abi.h"

// An actual PM provider, unlike the V9/V10 bare IOService nub.
// The hardware still belongs to the parent framebuffer; this service only forwards power-domain availability.
class XeGfxHDMIPortNub : public IOService {
    OSDeclareDefaultStructors(XeGfxHDMIPortNub)
    uint32_t fOrdinal=0;
public:
    unsigned ordinal() const {return __atomic_load_n(&fOrdinal,__ATOMIC_ACQUIRE);}
    bool start(IOService *p) override {
        if(!p||!IOService::start(p))return false;
        PMinit();p->joinPMtree(this);
        static IOPMPowerState states[2]={
          {kIOPMPowerStateVersion1,0,0,0,0,0,0,0,0,0,0,0},
          {kIOPMPowerStateVersion1,kIOPMDeviceUsable,kIOPMPowerOn,kIOPMPowerOn,0,0,0,0,0,0,0,0}};
        if(registerPowerDriver(this,states,2)!=kIOReturnSuccess){PMstop();return false;}
        changePowerStateTo(1);
        registerService();return true;
    }
    IOReturn setPowerState(unsigned long n,IOService *) override {
        __atomic_store_n(&fOrdinal,(uint32_t)n,__ATOMIC_RELEASE);
        return kIOPMAckImplied;
    }
    void stop(IOService *p) override {PMstop();IOService::stop(p);}
};
OSDefineMetaClassAndStructors(XeGfxHDMIPortNub,IOService)
class XeGfxIntelHDMIFramebuffer : public IOFramebuffer {
    OSDeclareDefaultStructors(XeGfxIntelHDMIFramebuffer)
    struct Irq { IOFBInterruptProc proc=nullptr; OSObject *target=nullptr; void *ref=nullptr; bool enabled=false; };
    Irq fVbl{}, fConnect{};
    IOTimerEventSource *fTimer=nullptr;
    IOWorkLoop *fLoop=nullptr;
    bool fStopping=false, fLastOnline=true, fVblLastOnline=false;
    uint32_t fOnline=0;
    // Boot-lifetime terminal retirement. No reconnect or new scanout.
    uint32_t fTerminalOffline=0,fDrainVbl=0,fDrainDeferred=0,fWakeDrainUsed=0;
    uint64_t fDrainStart=0;
    bool retiringOffline() const {
        return XeHdmiDrain::retiring(online(),false,__atomic_load_n(&fTerminalOffline,__ATOMIC_ACQUIRE)!=0);
    }
    uint64_t drainElapsed() const {
        const uint64_t start=__atomic_load_n(&fDrainStart,__ATOMIC_ACQUIRE),now=mach_absolute_time();
        if(!start||now<start)return UINT64_MAX;
        uint64_t ns=0;absolutetime_to_nanoseconds(now-start,&ns);return ns;
    }
    uint32_t fWsOpened=0,fVblCount=0;
    uint32_t fClientCount=0,fClientType=0,fClientResult=0,fEnableCount=0,fDdcCount=0,fPmOrdinal=0,fConnRegs=0,fConnCalls=0,fVblRegs=0,fVblEn=0,fVblDis=0,fVblPrime=0,fTimerTicks=0,fVblOn=0;
    IOPhysicalAddress fPhys=0;void *fKva=nullptr;bool fBootPrepared=false;
    uint8_t fEdid[XeModes::TransportBytes]={};unsigned fEdidLen=0;
    IOSimpleLock *fEdidLock=nullptr;
    bool fCatalogTwo=false; // immutable once registered
    uint64_t fSinkModeCaps=0; // EDID-verified eligibility, changes only offline
    uint64_t sinkCaps() const{return __atomic_load_n(&fSinkModeCaps,__ATOMIC_ACQUIRE);}
    uint32_t fPreferredMode=1;
    unsigned preferredMode() const{return __atomic_load_n(&fPreferredMode,__ATOMIC_ACQUIRE);}
    bool catalogMode(IODisplayModeID m) const{return XeModeCatalog::known(fCatalogTwo,m);}
    uint32_t fCurrentMode=1,fModeChanging=0;
    IOService *fModeOwner=nullptr;
    IOReturn (*fModeRequest)(IOService*,XeGfxIntelHDMIFramebuffer*,unsigned)=nullptr;
    OSData *fModeTiming[XeTiming::Count]={};
    IODisplayModeID modeID() const {return __atomic_load_n(&fCurrentMode,__ATOMIC_ACQUIRE);}
    bool validMode(IODisplayModeID m) const {return catalogMode(m)&&XeModeCatalog::allowed(sinkCaps(),m);}
    static uint32_t modeWidth(IODisplayModeID m){return XeTiming::get(m).h;}
    static uint32_t modeHeight(IODisplayModeID m){return XeTiming::get(m).v;}
    IOOptionBits flags(IODisplayModeID m) const {
        const uint64_t mask=sinkCaps();
        if(!catalogMode(m)||!XeModeCatalog::allowed(mask,m))return 0;
        return kDisplayModeValidFlag|kDisplayModeSafeFlag|
               (m==preferredMode()?kDisplayModeDefaultFlag:0);
    }
    bool online() const {return __atomic_load_n(&fOnline,__ATOMIC_ACQUIRE)!=0;}
    static void tick(OSObject *o,IOTimerEventSource *t) {
        auto *f=static_cast<XeGfxIntelHDMIFramebuffer*>(o);
        if(f->fStopping)return;
        __atomic_add_fetch(&f->fTimerTicks,1,__ATOMIC_RELAXED);
        const bool on=f->online();
        const bool retiring=f->retiringOffline();
        const uint64_t elapsed=retiring?f->drainElapsed():UINT64_MAX;
        const bool deferRemoval=XeHdmiDrain::delayNotify(on,retiring,f->fLastOnline,elapsed);
        // Only the existing enabled software VBL callback, bounded tail;
        // no hardware writes, no online lie, no rearm of a disabled VBL.
        if(!on&&XeHdmiDrain::vbl(on,retiring,f->fStopping,f->fVbl.enabled,f->fVbl.proc!=nullptr,elapsed)){
            __atomic_add_fetch(&f->fDrainVbl,1,__ATOMIC_RELAXED);
            __atomic_add_fetch(&f->fVblCount,1,__ATOMIC_RELAXED);
            f->fVbl.proc(f->fVbl.target,f->fVbl.ref);
        }
        if(deferRemoval)__atomic_add_fetch(&f->fDrainDeferred,1,__ATOMIC_RELAXED);
        // Report the explicitly published logical state, not a hardware poll.
        if(!deferRemoval&&f->fConnect.enabled&&f->fConnect.proc&&on!=f->fLastOnline){
            f->fLastOnline=on;__atomic_add_fetch(&f->fConnCalls,1,__ATOMIC_RELAXED);f->fConnect.proc(f->fConnect.target,f->fConnect.ref);
        }
        // The framebuffer was opened while offline. Give the first connected frame a VBL,
        // so IOGraphics can begin its normal throttle/reenable cycle. No forced continuous
        // interrupts after an explicit disable while already online.
        if(on&&!f->fVblLastOnline&&f->fVbl.proc){
            f->fVbl.enabled=true;
            __atomic_store_n(&f->fVblOn,1,__ATOMIC_RELEASE);
            __atomic_add_fetch(&f->fVblPrime,1,__ATOMIC_RELAXED);
        }
        f->fVblLastOnline=on;
        if(on&&f->fVbl.enabled&&f->fVbl.proc){
            __atomic_add_fetch(&f->fVblCount,1,__ATOMIC_RELAXED);
            f->fVbl.proc(f->fVbl.target,f->fVbl.ref);
        }
        if(!f->fStopping)t->setTimeoutUS(XeTiming::timerUS(f->modeID()));
    }
    bool timer() {
        if(fTimer)return true;
        auto *wl=getWorkLoop();if(!wl)return false;
        auto *t=IOTimerEventSource::timerEventSource(this,tick);
        if(!t)return false;
        if(wl->addEventSource(t)!=kIOReturnSuccess){t->release();return false;}
        fTimer=t;fLoop=wl;fLoop->retain();fTimer->setTimeoutUS(XeTiming::timerUS(modeID()));return true;
    }
public:
    bool configure(IOPhysicalAddress phys,void *kva,const uint8_t *edid,unsigned n,uint64_t controllerId,bool prefer=true) {
        if(!phys||!kva||!controllerId||(phys&0xfff)||n>sizeof fEdid||(n&&(!edid||!XeModeCatalog::caps(prefer,edid,n))))return false;
        if(!fEdidLock)fEdidLock=IOSimpleLockAlloc();
        if(!fEdidLock)return false;
        fPhys=phys;fKva=kva;fEdidLen=n;if(n)bcopy(edid,fEdid,n);
        fCatalogTwo=prefer;
        const uint64_t mask=XeModeCatalog::caps(fCatalogTwo,edid,n);
        __atomic_store_n(&fSinkModeCaps,mask,__ATOMIC_RELEASE);
        __atomic_store_n(&fPreferredMode,XeModeCatalog::defaultMode(edid,n,mask),__ATOMIC_RELEASE);
        for(unsigned id=1;id<=XeModeCatalog::count(fCatalogTwo);++id){
            const auto &m=XeTiming::get(id);
            const uint32_t t[NVK5_TIMING_WORDS]={NVK5_TIMING_TAG,m.khz*1000,m.h,m.hs,m.he,m.ht,m.v,m.vs,m.ve,m.vt,m.millihz,m.polarity&1u,(m.polarity>>1)&1u};
            fModeTiming[id-1]=OSData::withBytes(t,sizeof t);
            if(!fModeTiming[id-1])return false;
        }
        if(!commitMode(preferredMode()))return false;
        setProperty("XeFBHDMIModeCaps",(unsigned long long)sinkCaps(),64);
        return setProperty("IOMatchCategory","IOFramebuffer")&&
               setProperty("IOFBDependentID",(unsigned long long)controllerId,64)&&
               setProperty("IOFBDependentIndex",1ull,32)&&
               setProperty("XeFBHDMINative",kOSBooleanTrue);
    }
    void prepareBoot(){__atomic_store_n(&fBootPrepared,true,__ATOMIC_RELEASE);}
    void retireBoot(){__atomic_store_n(&fBootPrepared,false,__ATOMIC_RELEASE);}
    unsigned nativeMode() const{return modeID();}
    bool modeAllowed(unsigned id) const{return validMode(id);}
    void setModeOwner(IOService *owner,IOReturn(*request)(IOService*,XeGfxIntelHDMIFramebuffer*,unsigned)){
        if(owner&&!fModeOwner){owner->retain();fModeOwner=owner;fModeRequest=request;}
    }
    void setChanging(bool on){__atomic_store_n(&fModeChanging,on?1u:0u,__ATOMIC_RELEASE);}
    bool commitMode(unsigned id){
        return validMode(id)&&publishMode(id);
    }
    // Called offline with verified new mask, before publishing that mask.
    bool publishMode(unsigned id){
        if(!catalogMode(id)||!fModeTiming[id-1]||!setProperty("NVRMTiming",fModeTiming[id-1]))return false;
        __atomic_store_n(&fCurrentMode,(uint32_t)id,__ATOMIC_RELEASE);
        setProperty("XeFBHDMIMode",(unsigned long long)modeWidth(id),32);
        setProperty("XeFBHDMIModeID",(unsigned long long)id,32);
        setProperty("XeFBHDMIRefreshMilliHz",(unsigned long long)XeTiming::get(id).millihz,32);
        return true;
    }
    void setOnline(bool on,bool terminal=false){
        if(!fEdidLock){__atomic_store_n(&fOnline,0u,__ATOMIC_RELEASE);return;}
        IOInterruptState is=IOSimpleLockLockDisableInterrupt(fEdidLock);
        const bool already=__atomic_load_n(&fTerminalOffline,__ATOMIC_ACQUIRE)!=0;
        if(!on&&terminal&&!already){
            __atomic_store_n(&fDrainStart,mach_absolute_time(),__ATOMIC_RELEASE);
            __atomic_store_n(&fTerminalOffline,1u,__ATOMIC_RELEASE);
        }
        __atomic_store_n(&fOnline,on&&fEdidLen&&!already?1u:0u,__ATOMIC_RELEASE);
        if(on)retireBoot();
        IOSimpleLockUnlockEnableInterrupt(fEdidLock,is);
    }
    bool drainOnline() const{return online();}
    void drainInfo(unsigned &terminal,unsigned &vbl,unsigned &deferred,unsigned &wake) const{
        terminal=retiringOffline()?1u:0u;
        vbl=__atomic_load_n(&fDrainVbl,__ATOMIC_ACQUIRE);
        deferred=__atomic_load_n(&fDrainDeferred,__ATOMIC_ACQUIRE);
        wake=__atomic_load_n(&fWakeDrainUsed,__ATOMIC_ACQUIRE);
    }
    bool sameEdid(const uint8_t *e,unsigned n) const {
        if(!fEdidLock||!e||!n||n>sizeof fEdid)return false;
        IOInterruptState is=IOSimpleLockLockDisableInterrupt(fEdidLock);
        const bool same=n==fEdidLen&&!memcmp(e,fEdid,n);
        IOSimpleLockUnlockEnableInterrupt(fEdidLock,is);return same;
    }
    void free() override {
        if(fEdidLock){IOSimpleLockFree(fEdidLock);fEdidLock=nullptr;}
        for(auto *rec:fModeTiming)if(rec)rec->release();
        if(fModeOwner){fModeOwner->release();fModeOwner=nullptr;}
        IOFramebuffer::free();
    }
    unsigned connRegs() const {return __atomic_load_n(&fConnRegs,__ATOMIC_ACQUIRE);}
    unsigned connCalls() const {return __atomic_load_n(&fConnCalls,__ATOMIC_ACQUIRE);}
    unsigned opened() const {return __atomic_load_n(&fWsOpened,__ATOMIC_ACQUIRE);}
    unsigned vbls() const {return __atomic_load_n(&fVblCount,__ATOMIC_ACQUIRE);}
    unsigned vblRegs() const {return __atomic_load_n(&fVblRegs,__ATOMIC_ACQUIRE);}
    unsigned vblEn() const {return __atomic_load_n(&fVblEn,__ATOMIC_ACQUIRE);}
    unsigned vblDis() const {return __atomic_load_n(&fVblDis,__ATOMIC_ACQUIRE);}
    unsigned vblPrime() const {return __atomic_load_n(&fVblPrime,__ATOMIC_ACQUIRE);}
    unsigned timerTicks() const {return __atomic_load_n(&fTimerTicks,__ATOMIC_ACQUIRE);}
    unsigned vblOn() const {return __atomic_load_n(&fVblOn,__ATOMIC_ACQUIRE);}
    unsigned clients() const {return __atomic_load_n(&fClientCount,__ATOMIC_ACQUIRE);}
    unsigned clientType() const {return __atomic_load_n(&fClientType,__ATOMIC_ACQUIRE);}
    unsigned clientResult() const {return __atomic_load_n(&fClientResult,__ATOMIC_ACQUIRE);}
    unsigned enables() const {return __atomic_load_n(&fEnableCount,__ATOMIC_ACQUIRE);}
    unsigned ddcReads() const {return __atomic_load_n(&fDdcCount,__ATOMIC_ACQUIRE);}
    unsigned powerOrdinal() const {return __atomic_load_n(&fPmOrdinal,__ATOMIC_ACQUIRE);}
    IOReturn newUserClient(task_t task,void *security,UInt32 type,IOUserClient **out) override {
        __atomic_add_fetch(&fClientCount,1,__ATOMIC_RELAXED);
        __atomic_store_n(&fClientType,type,__ATOMIC_RELEASE);
        const IOReturn result=IOFramebuffer::newUserClient(task,security,type,out);
        __atomic_store_n(&fClientResult,(uint32_t)result,__ATOMIC_RELEASE);return result;
    }
    bool start(IOService *p) override {
        if(!fPhys||(!fEdidLen&&!__atomic_load_n(&fBootPrepared,__ATOMIC_ACQUIRE))||(!online()&&!__atomic_load_n(&fBootPrepared,__ATOMIC_ACQUIRE)))return false;
        if(!IOFramebuffer::start(p))return false;
        static IOPMPowerState states[2]={
          {kIOPMPowerStateVersion1,0,0,0,0,0,0,0,0,0,0,0},
          {kIOPMPowerStateVersion1,kIOPMDeviceUsable,kIOPMPowerOn,kIOPMPowerOn,0,0,0,0,0,0,0,0}};
        registerPowerDriver(this,states,2);
        changePowerStateTo(1);
        return true;
    }
    void stop(IOService *p) override {
        setOnline(false);fStopping=true;
        if(fTimer){fTimer->cancelTimeout();fLoop->removeEventSource(fTimer);fTimer->release();fTimer=nullptr;fLoop->release();fLoop=nullptr;}
        IOFramebuffer::stop(p);
    }
    IOReturn enableController() override{
        __atomic_add_fetch(&fEnableCount,1,__ATOMIC_RELAXED);
        return fPhys?kIOReturnSuccess:kIOReturnNotReady;
    }
    bool isConsoleDevice() override{return false;}
    IODeviceMemory *getApertureRange(IOPixelAperture a) override{
        return a==kIOFBSystemAperture&&fPhys?IODeviceMemory::withRange(fPhys,XeSurface::BYTES):nullptr;
    }
    IOReturn callPlatformFunction(const OSSymbol *fn,bool wait,void *p1,void *p2,void *p3,void *p4) override{
        if(fn&&fn->isEqualTo(NVRM_VRAM_FN_SCANOUT)){
            auto *q=static_cast<NVRMVramRequest*>(p1);
            if(!q||q->version!=NVRM_VRAM_ABI_VERSION)return kIOReturnBadArgument;
            // Explicit offline receipt only for this retired child; no memory pointer.
            if(retiringOffline())return kIOReturnOffline;
            if(__atomic_load_n(&fModeChanging,__ATOMIC_ACQUIRE)||(!online()&&!__atomic_load_n(&fBootPrepared,__ATOMIC_ACQUIRE))||!fPhys||!fKva)return kIOReturnNotReady;
            q->kva=fKva;q->phys=fPhys;q->size=q->actualSize=XeSurface::BYTES;
            const auto id=modeID();q->width=modeWidth(id);q->height=modeHeight(id);q->pitch=XeSurface::PITCH;
            return kIOReturnSuccess;
        }
        return IOFramebuffer::callPlatformFunction(fn,wait,p1,p2,p3,p4);
    }
    IODeviceMemory *getVRAMRange() override{return getApertureRange(kIOFBSystemAperture);}
    const char *getPixelFormats() override{return IO32BitDirectPixels "\0";}
    IOItemCount getDisplayModeCount() override{return XeModeCatalog::count(fCatalogTwo);}
    IOReturn getDisplayModes(IODisplayModeID *m) override{
        if(!m)return kIOReturnBadArgument;
        for(unsigned id=1;id<=XeModeCatalog::count(fCatalogTwo);++id)m[id-1]=id;return kIOReturnSuccess;
    }
    IOReturn getInformationForDisplayMode(IODisplayModeID m,IODisplayModeInformation *i) override{
        if(!catalogMode(m)||!i)return kIOReturnBadArgument;
        bzero(i,sizeof(*i));i->nominalWidth=modeWidth(m);i->nominalHeight=modeHeight(m);i->refreshRate=uint32_t((uint64_t(XeTiming::get(m).millihz)*65536+500)/1000);
        i->maxDepthIndex=0;i->flags=flags(m);return kIOReturnSuccess;
    }
    UInt64 getPixelFormatsForDisplayMode(IODisplayModeID,IOIndex) override{return 0;}
    IOReturn getPixelInformation(IODisplayModeID m,IOIndex d,IOPixelAperture a,IOPixelInformation *i) override{
        if(!catalogMode(m)||d||a!=kIOFBSystemAperture||!i)return kIOReturnUnsupportedMode;
        bzero(i,sizeof(*i));i->bytesPerRow=XeSurface::PITCH;i->bitsPerPixel=32;i->pixelType=kIORGBDirectPixels;
        i->componentCount=3;i->bitsPerComponent=8;i->componentMasks[0]=0xff0000;
        i->componentMasks[1]=0xff00;i->componentMasks[2]=0xff;
        strlcpy(i->pixelFormat,IO32BitDirectPixels,sizeof i->pixelFormat);
        i->activeWidth=modeWidth(m);i->activeHeight=modeHeight(m);return kIOReturnSuccess;
    }
    IOReturn getCurrentDisplayMode(IODisplayModeID *m,IOIndex *d) override{
        if(!m||!d)return kIOReturnBadArgument;*m=modeID();*d=0;return kIOReturnSuccess;
    }
    IOReturn getStartupDisplayMode(IODisplayModeID *m,IOIndex *d) override{return getCurrentDisplayMode(m,d);}
    IOReturn getTimingInfoForDisplayMode(IODisplayModeID m,IOTimingInformation *i) override{
        if(!catalogMode(m)||!i)return kIOReturnUnsupportedMode;
        bzero(i,sizeof(*i));i->appleTimingID=kIOTimingIDInvalid;
        const auto &q=XeTiming::get(m);
        auto &d=i->detailedInfo.v2;d.pixelClock=d.minPixelClock=d.maxPixelClock=uint64_t(q.khz)*1000;
        d.horizontalActive=q.h;d.horizontalBlanking=q.ht-q.h;
        d.horizontalSyncOffset=q.hs-q.h;d.horizontalSyncPulseWidth=q.he-q.hs;
        d.verticalActive=q.v;d.verticalBlanking=q.vt-q.v;
        d.verticalSyncOffset=q.vs-q.v;d.verticalSyncPulseWidth=q.ve-q.vs;
        d.horizontalSyncConfig=(q.polarity&1)?kIOSyncPositivePolarity:0;d.verticalSyncConfig=(q.polarity&2)?kIOSyncPositivePolarity:0;
        i->flags=kIODetailedTimingValid;return kIOReturnSuccess;
    }
    IOReturn setDisplayMode(IODisplayModeID m,IOIndex d) override{
        if(d||!validMode(m))return kIOReturnUnsupportedMode;
        if(m==modeID())return kIOReturnSuccess;
        if(fStopping||!fModeOwner||!fModeRequest)return kIOReturnNotReady;
        return fModeRequest(fModeOwner,this,m);
    }
    IOReturn setStartupDisplayMode(IODisplayModeID m,IOIndex d) override{
        // WindowServer records a preference after the mode commit. Do not
        // reprogram the physical link from this callback.
        return XeHdmiReview::startupModeAllowed(d,validMode(m))?kIOReturnSuccess:kIOReturnUnsupportedMode;
    }
    IOItemCount getConnectionCount() override{return 1;}
    bool hasDDCConnect(IOIndex i) override{return i==0&&online();}
    IOReturn getDDCBlock(IOIndex i,UInt32 block,IOSelect t,IOOptionBits,UInt8 *data,IOByteCount *len) override{
        if(i||t!=kIODDCBlockTypeEDID||!block||!data||!len||*len<128||!fEdidLock)return kIOReturnUnsupported;
        IOInterruptState is=IOSimpleLockLockDisableInterrupt(fEdidLock);
        const bool ok=online()&&block<=fEdidLen/128;
        if(ok){bcopy(fEdid+(block-1)*128,data,128);*len=128;}
        IOSimpleLockUnlockEnableInterrupt(fEdidLock,is);
        if(!ok)return kIOReturnUnsupported;
        __atomic_add_fetch(&fDdcCount,1,__ATOMIC_RELAXED);
        return kIOReturnSuccess;
    }
    IOReturn getAttributeForConnection(IOIndex i,IOSelect a,uintptr_t *v) override{
        if(i)return kIOReturnBadArgument;
        if(a==kConnectionSupportsHLDDCSense)return kIOReturnSuccess;
        if(!v)return kIOReturnBadArgument;
        switch(a){
          case kConnectionEnable:case kConnectionCheckEnable:*v=online()?1:0;return kIOReturnSuccess;
          case kConnectionFlags:*v=0;return kIOReturnSuccess;
          case kConnectionEnableAudio:*v=0;return kIOReturnSuccess;
          case kConnectionColorModesSupported:case kConnectionColorMode:*v=1;return kIOReturnSuccess;
          case kConnectionColorDepthsSupported:case kConnectionControllerColorDepth:case kConnectionControllerDepthsSupported:*v=2;return kIOReturnSuccess;
          default:return IOFramebuffer::getAttributeForConnection(i,a,v);
        }
    }
    IOReturn setAttributeForConnection(IOIndex i,IOSelect a,uintptr_t v) override{
        if(i)return kIOReturnBadArgument;
        switch(a){
          case kConnectionProbe:return online()?kIOReturnSuccess:kIOReturnNotReady;
          case kConnectionPower:case kConnectionColorMode:case kConnectionControllerColorDepth:
          case kConnectionDisplayFlags:case kConnectionFlags:return kIOReturnSuccess;
          default:return IOFramebuffer::setAttributeForConnection(i,a,v);
        }
    }
    IOReturn connectFlags(IOIndex i,IODisplayModeID m,IOOptionBits *v) override{
        if(i||!catalogMode(m)||!v)return kIOReturnBadArgument;*v=flags(m);return kIOReturnSuccess;
    }
    IOReturn getAttribute(IOSelect a,uintptr_t *v) override{
        if(a==kIOHardwareCursorAttribute){if(v)*v=0;return kIOReturnSuccess;}
        return IOFramebuffer::getAttribute(a,v);
    }
    IOReturn setAttribute(IOSelect a,uintptr_t v) override{
        if(a==kIOWindowServerActiveAttribute){__atomic_store_n(&fWsOpened,(uint32_t)v,__ATOMIC_RELEASE);return kIOReturnSuccess;}
        return IOFramebuffer::setAttribute(a,v);
    }
    IOReturn setPowerState(unsigned long ord,IOService *) override{
        const unsigned old=__atomic_exchange_n(&fPmOrdinal,(uint32_t)ord,__ATOMIC_ACQ_REL);
        if(!ord)setOnline(false,online());
        // Sleep/wake can arrive in the child before the parent. Preserve the
        // permanent retirement receipt and permit one bounded wake drain.
        if(ord&&!old&&retiringOffline()&&!__atomic_exchange_n(&fWakeDrainUsed,1u,__ATOMIC_ACQ_REL))
            __atomic_store_n(&fDrainStart,mach_absolute_time(),__ATOMIC_RELEASE);
        handleEvent(ord?kIOFBNotifyDidPowerOn:kIOFBNotifyWillPowerOff);return kIOPMAckImplied;
    }
    IOReturn registerForInterruptType(IOSelect a,IOFBInterruptProc proc,OSObject *target,void *ref,void **iref) override{
        auto *q=a==kIOFBVBLInterruptType?&fVbl:a==kIOFBConnectInterruptType?&fConnect:nullptr;
        if(!q||q->proc||!proc||!iref||fStopping||!timer())return kIOReturnUnsupported;
        const bool connect=q==&fConnect;
        *q={proc,target,ref,true};
        if(connect){fLastOnline=online();__atomic_add_fetch(&fConnRegs,1,__ATOMIC_RELAXED);}
        else {
            // Like the existing NMIntelFB callback, VBL starts armed but never fires offline.
            __atomic_add_fetch(&fVblRegs,1,__ATOMIC_RELAXED);
            __atomic_store_n(&fVblOn,1,__ATOMIC_RELEASE);
        }
        *iref=q;return kIOReturnSuccess;
    }
    IOReturn unregisterInterrupt(void *ref) override{
        if(ref==&fVbl){fVbl={};__atomic_store_n(&fVblOn,0,__ATOMIC_RELEASE);}else if(ref==&fConnect)fConnect={};else return kIOReturnBadArgument;
        return kIOReturnSuccess;
    }
    IOReturn setInterruptState(void *ref,UInt32 state) override{
        if(ref==&fVbl){
            fVbl.enabled=state!=0;
            __atomic_store_n(&fVblOn,state?1u:0u,__ATOMIC_RELEASE);
            if(state)__atomic_add_fetch(&fVblEn,1,__ATOMIC_RELAXED);
            else __atomic_add_fetch(&fVblDis,1,__ATOMIC_RELAXED);
        }else if(ref==&fConnect)fConnect.enabled=state!=0;else return kIOReturnBadArgument;
        return kIOReturnSuccess;
    }
    IOReturn setGammaTable(UInt32,UInt32,UInt32,void *) override{return kIOReturnSuccess;}
    IOReturn setGammaTable(UInt32,UInt32,UInt32,void *,bool) override{return kIOReturnSuccess;}
    IOReturn setCLUTWithEntries(IOColorEntry *,UInt32,UInt32,IOOptionBits) override{return kIOReturnSuccess;}
    IOReturn setApertureEnable(IOPixelAperture,IOOptionBits) override{return kIOReturnSuccess;}
};
OSDefineMetaClassAndStructors(XeGfxIntelHDMIFramebuffer,IOFramebuffer)
