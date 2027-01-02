// The part of macOS that kexts/XeGfxIntelFB uses, for a program on the host: objects, the registry, memory, locks, time, thread
// calls, sysctls, boot-args, and Apple's boot framebuffer (IONDRVFramebuffer). See sim.cpp. One thread and a clock of its own:
// time passes only in IODelay, IOSleep and register accesses, so a five second wait takes no time and every run is the same.
// What would panic or hang a real kernel is a fault here: sleeping with a spin lock held, taking a lock twice, two locks taken in
// both orders, a lock released by nobody who holds it.
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdarg.h>
#include <errno.h>
#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include <IOKit/IOReturn.h>
#include <IOKit/IOTypes.h>
#include <IOKit/graphics/IOGraphicsTypes.h>
#include <IOKit/graphics/IOFramebufferShared.h>
#include <IOKit/pwr_mgt/IOPM.h>
#include <mach/mach_time.h>
#include <sys/sysctl.h>
// the names that the C library has too
#define mach_absolute_time simAbsolute
#define mach_continuous_time simContinuous
#define sysctlbyname simSysctlByName
#undef SYSCTL_INT
#undef SYSCTL_PROC
#undef SYSCTL_DECL
#undef CTLFLAG_RD
#undef CTLFLAG_RW
#undef CTLFLAG_LOCKED
#undef CTLFLAG_ANYBODY
#undef CTLTYPE_INT
#undef CTLTYPE_STRING

// --- the run ---
struct Sim {
    uint64_t ns = 1000000000ull, slept = 0;           // awake time since boot; time asleep
    bool trace = false; std::string phase = "start"; std::vector<std::string> faults, log; std::map<std::string, long> args;
};
inline Sim &sim() { static Sim s; return s; }
__attribute__((format(printf, 1, 2))) inline std::string str(const char *f, ...) {
    char b[1200]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); return b;
}
inline void fault(const std::string &s) {             // once per phase
    const std::string t = sim().phase + ": " + s;
    if (std::find(sim().faults.begin(), sim().faults.end(), t) != sim().faults.end()) return;
    sim().faults.push_back(t); if (sim().trace) printf("%10.3f ms  FAULT %s\n", sim().ns / 1e6, t.c_str());
}
void hwAdvance();                                      // hw.h: the hardware up to now

// --- log ---
__attribute__((format(printf, 1, 2))) inline void IOLog(const char *f, ...) {
    char b[2400]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a);
    std::string s = b; while (!s.empty() && s.back() == '\n') s.pop_back();
    sim().log.push_back(s); if (sim().trace) printf("%10.3f ms  %s\n", sim().ns / 1e6, s.c_str());
}
inline bool logged(const char *what) { for (auto &l : sim().log) if (l.find(what) != std::string::npos) return true; return false; }

// --- locks ---
struct SimLock { bool held = false, spin = false; int id; std::string name; };
typedef SimLock IOLock; typedef SimLock IOSimpleLock; typedef int IOInterruptState;
struct Locks { std::vector<SimLock *> held; std::set<std::pair<int, int>> order; int ids = 0; };
inline Locks &locks() { static Locks l; return l; }
inline bool spinHeld() { for (auto *l : locks().held) if (l->spin) return true; return false; }
inline void mayBlock(const char *what) { if (spinHeld()) fault(str("%s with a spin lock held: a real kernel panics", what)); }
inline void lockIt(SimLock *l) {
    if (!l) { fault("a null lock is taken"); return; }
    if (l->held) { fault("a lock is taken twice by the same thread: a real kernel hangs"); return; }
    for (auto *h : locks().held) {
        locks().order.insert({ h->id, l->id });
        if (locks().order.count({ l->id, h->id })) fault(str("locks %d and %d are taken in both orders", h->id, l->id));
    }
    l->held = true; locks().held.push_back(l);
}
inline void unlockIt(SimLock *l) {
    if (!l || !l->held) { fault("a lock that is not held is released"); return; }
    l->held = false; auto &v = locks().held; v.erase(std::find(v.begin(), v.end(), l));
}
inline IOLock *IOLockAlloc() { auto *l = new SimLock; l->id = ++locks().ids; return l; }
inline IOSimpleLock *IOSimpleLockAlloc() { auto *l = IOLockAlloc(); l->spin = true; return l; }
inline void IOSimpleLockFree(IOSimpleLock *l) { if (l->held) fault("a held simple lock is freed"); delete l; }
inline void IOLockFree(IOLock *l) { if (l->held) fault("a held lock is freed"); delete l; }
inline void IOLockLock(IOLock *l) { mayBlock("IOLockLock"); lockIt(l); }
inline void IOLockUnlock(IOLock *l) { unlockIt(l); }
inline IOInterruptState IOSimpleLockLockDisableInterrupt(IOSimpleLock *l) { lockIt(l); return 0; }
inline void IOSimpleLockUnlockEnableInterrupt(IOSimpleLock *l, IOInterruptState) { unlockIt(l); }
inline bool OSCompareAndSwapPtr(void *was, void *now, void *volatile *at) { if (*at != was) return false; *at = now; return true; }

// --- time, and what else runs meanwhile: thread calls and events of the test. They run at the top level or while the driver sleeps
// without any lock: a second thread that needs a lock would wait for it, which one thread cannot do.
typedef void *thread_call_param_t; typedef void (*thread_call_func_t)(thread_call_param_t, thread_call_param_t);
struct SimCall { thread_call_func_t fn; void *a; std::function<void()> ev; bool on = false, busy = false; uint64_t at = 0; };
typedef SimCall *thread_call_t;
inline std::vector<SimCall *> &calls() { static std::vector<SimCall *> v; return v; }
#define kMillisecondScale 1000000u
#define kSecondScale 1000000000u
#ifndef NSEC_PER_SEC
#define NSEC_PER_SEC 1000000000ull
#endif
inline void runDue() {
    static int depth = 0;
    if (depth > 3 || !locks().held.empty()) return;
    for (size_t i = 0; i < calls().size(); i++) {
        SimCall *c = calls()[i];
        if (!c->on || c->busy || c->at > sim().ns) continue;
        c->on = false; c->busy = true; depth++;
        if (c->ev) c->ev(); else c->fn(c->a, nullptr);
        c->busy = false; depth--;
        if (!locks().held.empty()) { fault("a thread call returned with a lock held"); locks().held.clear(); }
    }
}
inline void pass(uint64_t ns) { sim().ns += ns; hwAdvance(); }
inline void IODelay(unsigned us) { if (us > 1000 && spinHeld()) fault(str("%u us of busy wait with interrupts off", us)); pass(us * 1000ull); }
inline void IOSleep(unsigned ms) {
    mayBlock("IOSleep");
    const uint64_t end = sim().ns + ms * 1000000ull;
    runDue();
    while (sim().ns < end) { pass(std::min<uint64_t>(1000000, end - sim().ns)); runDue(); }
}
inline uint64_t mach_absolute_time() { return sim().ns; }
inline uint64_t mach_continuous_time() { return sim().ns + sim().slept; }
inline void absolutetime_to_nanoseconds(uint64_t a, uint64_t *n) { *n = a; }
inline void nanoseconds_to_absolutetime(uint64_t n, uint64_t *a) { *a = n; }
inline void clock_interval_to_deadline(uint32_t n, uint64_t scale, uint64_t *d) { *d = sim().ns + n * scale; }
inline thread_call_t thread_call_allocate(thread_call_func_t f, thread_call_param_t a) { auto *c = new SimCall { f, a, {} }; calls().push_back(c); return c; }
inline bool thread_call_enter_delayed(thread_call_t c, uint64_t at) { const bool was = c->on; c->on = true; c->at = at; return was; }
inline bool thread_call_enter(thread_call_t c) { return thread_call_enter_delayed(c, sim().ns); }
inline bool thread_call_cancel(thread_call_t c) { const bool was = c->on; c->on = false; return was; }
inline void after(unsigned ms, std::function<void()> f) { calls().push_back(new SimCall { nullptr, nullptr, std::move(f), true, false, sim().ns + ms * 1000000ull }); }

// --- objects ---
class OSObject {
public:
    int refs = 1;
    virtual ~OSObject() {}
    virtual void free() {}
    virtual bool init() { return true; }
    virtual const char *cls() const { return "OSObject"; }
    void retain() { refs++; }
    void release() { if (--refs == 0) delete this; }
    const OSObject *metaCast(const char *n) const { return !strcmp(n, cls()) ? this : nullptr; }
};
template <class T, class U> static T *simCast(U *o) { return o ? dynamic_cast<T *>(static_cast<OSObject *>(const_cast<typename std::remove_const<U>::type *>(o))) : nullptr; }
#define OSDynamicCast(T, o) simCast<T>(o)
#define OSDeclareDefaultStructors(c)
#define OSDefineMetaClassAndStructors(c, s)
class OSBoolean : public OSObject {};
inline OSBoolean *osTrue() { static OSBoolean b; return &b; }
inline OSBoolean *osFalse() { static OSBoolean b; return &b; }
#define kOSBooleanTrue osTrue()
#define kOSBooleanFalse osFalse()
class OSData : public OSObject {
public:
    std::vector<uint8_t> v;
    static OSData *withBytes(const void *p, unsigned n) { auto *d = new OSData; d->v.assign((const uint8_t *)p, (const uint8_t *)p + n); return d; }
    unsigned getLength() const { return (unsigned)v.size(); }
    const void *getBytesNoCopy() const { return v.data(); }
};
class OSString : public OSObject {
public:
    std::string s;
    static OSString *withCString(const char *c) { auto *o = new OSString; o->s = c; return o; }
    const char *getCStringNoCopy() const { return s.c_str(); }
    bool isEqualTo(const char *c) const { return s == c; }
};
class OSSymbol : public OSString {
public:
    static const OSSymbol *withCStringNoCopy(const char *c) { auto *o = new OSSymbol; o->s = c; return o; }
    void release() const { const_cast<OSSymbol *>(this)->OSObject::release(); }
};
class OSNumber : public OSObject {
public:
    uint64_t n = 0;
    static OSNumber *withNumber(unsigned long long v, unsigned) { auto *o = new OSNumber; o->n = v; return o; }
    uint32_t unsigned32BitValue() const { return (uint32_t)n; }
    uint64_t unsigned64BitValue() const { return n; }
};
class OSDictionary : public OSObject {
public:
    std::map<std::string, OSObject *> m;
    static OSDictionary *withDictionary(const OSDictionary *d) { auto *o = new OSDictionary; for (auto &e : d->m) o->setObject(e.first.c_str(), e.second); return o; }
    ~OSDictionary() override { for (auto &e : m) e.second->release(); }
    bool setObject(const char *k, OSObject *o) { o->retain(); auto &e = m[k]; if (e) e->release(); e = o; return true; }
    OSObject *getObject(const char *k) const { auto i = m.find(k); return i == m.end() ? nullptr : i->second; }
};
class OSIterator : public OSObject {
public:
    std::vector<OSObject *> v; size_t at = 0;
    OSObject *getNextObject() { return at < v.size() ? v[at++] : nullptr; }
};

// --- registry ---
struct IORegistryPlane {}; inline IORegistryPlane *simPlane() { static IORegistryPlane p; return &p; }
#define gIODTPlane simPlane()
#define kIORegistryIterateRecursively 1
class IORegistryEntry : public OSObject {
public:
    OSDictionary props;
    static IORegistryEntry *options() { static IORegistryEntry o; return &o; }
    static IORegistryEntry *fromPath(const char *, const IORegistryPlane *) { options()->retain(); return options(); }
    static const IORegistryPlane *getPlane(const char *) { return nullptr; }      // no ACPI tree: no display mux here
    void removeProperty(const char *k) { auto i=props.m.find(k); if(i!=props.m.end()){i->second->release();props.m.erase(i);} }
    OSObject *getProperty(const char *k) const { return props.getObject(k); }
    OSObject *copyProperty(const char *k) const { auto *o = props.getObject(k); if (o) o->retain(); return o; }
    bool setProperty(const char *k, OSObject *o) { mayBlock("setProperty"); return props.setObject(k, o); }
    bool own(const char *k, OSObject *o) { const bool r = setProperty(k, o); o->release(); return r; }
    bool setProperty(const char *k, const char *s) { return own(k, OSString::withCString(s)); }
    bool setProperty(const char *k, void *p, unsigned n) { return own(k, OSData::withBytes(p, n)); }
    bool setProperty(const char *k, unsigned long long v, unsigned b) { return own(k, OSNumber::withNumber(v, b)); }
    const char *getLocation(const IORegistryPlane *) const { return nullptr; }
    bool getPath(char *, int *, const IORegistryPlane *) const { return false; }
    IORegistryEntry *metaCast(const char *) { return nullptr; }
    using OSObject::metaCast;
};
class IORegistryIterator : public OSObject {
public:
    static IORegistryIterator *iterateOver(const IORegistryPlane *, int) { return nullptr; }
    IORegistryEntry *getNextObject() { return nullptr; }
};
class IOService : public IORegistryEntry {
public:
    IOService *provider = nullptr;
    IOService *getProvider() const { return provider; }
    // HDMI is not modelled by this panel simulator. Fail if a scenario accidentally reaches it.
    virtual bool start(IOService *) { fault("unmodelled IOService start"); return false; }
    virtual void stop(IOService *) { fault("unmodelled IOService stop"); }
    bool attach(IOService *) { fault("unmodelled HDMI attach"); return false; }
    void detach(IOService *) { fault("unmodelled HDMI detach"); }
    bool terminate(unsigned = 0) { fault("unmodelled HDMI terminate"); return false; }
    bool isInactive() const { return false; }
    void registerService() { fault("unmodelled HDMI registration"); }
    void PMinit() { fault("unmodelled HDMI PMinit"); }
    void PMstop() { fault("unmodelled HDMI PMstop"); }
    void joinPMtree(IOService *) { fault("unmodelled HDMI PM tree"); }
    void changePowerStateTo(unsigned long) { fault("unmodelled HDMI power transition"); }
    unsigned long getPowerState() const { return 0; }
    virtual IOReturn setPowerState(unsigned long, IOService *) { fault("unmodelled HDMI power state"); return kIOReturnUnsupported; }
    virtual IOReturn registerPowerDriver(IOService *, struct IOPMPowerState *, unsigned long) { fault("unmodelled HDMI PM driver"); return kIOReturnUnsupported; }
    void setName(const char *) { fault("unmodelled HDMI naming"); }
    uint64_t getRegistryEntryID() const { return 0; }
    std::vector<OSObject *> clients;
    OSIterator *getClientIterator() const { auto *i = new OSIterator; i->v = clients; return i; }
    virtual IOReturn callPlatformFunction(const OSSymbol *, bool, void *, void *, void *, void *) { return kIOReturnUnsupported; }
    virtual void systemWillShutdown(IOOptionBits) {}
};
class IOACPIPlatformDevice : public IOService {
public:
    IOReturn validateObject(const char *) { return kIOReturnNotFound; }
    IOReturn evaluateObject(const char *, OSObject **, OSObject **, unsigned) { return kIOReturnNotFound; }
};
inline std::map<std::string, IOService *> &services() { static std::map<std::string, IOService *> m; return m; }
inline OSDictionary *serviceMatching(const char *n) { auto *d = new OSDictionary; auto *s = OSString::withCString(n); d->setObject("IOProviderClass", s); s->release(); return d; }
inline IOService *copyMatchingService(OSDictionary *d) {
    mayBlock("copyMatchingService");
    auto i = services().find(static_cast<OSString *>(d->getObject("IOProviderClass"))->s);
    if (i == services().end()) return nullptr;
    i->second->retain(); return i->second;
}

// --- memory: every piece gets a made-up physical address, so that the GGTT can be followed back ---
typedef uint64_t addr64_t;
#define kernel_task 0
enum { kIODirectionInOut = 3, kIOMemoryPhysicallyContiguous = 0x10, kIOMemoryMapperNone = 0x800, kEnabledInterruptState = 1 };
struct Phys { std::vector<uint8_t> mem; uint64_t pa; };
inline std::map<uint64_t, Phys *> &physMap() { static std::map<uint64_t, Phys *> m; return m; }
inline Phys *physNew(uint64_t bytes, uint64_t at = 0) {
    static uint64_t next = 0x100000000ull; auto *p = new Phys; bytes = (bytes + 4095) & ~4095ull; p->mem.resize(bytes + 4096);
    p->pa = at ? at : next; if (!at) next += bytes + 0x10000; physMap()[p->pa] = p; return p;
}
inline Phys *physAt(uint64_t pa) { auto i = physMap().upper_bound(pa); if (i == physMap().begin()) return nullptr; --i; return pa < i->first + i->second->mem.size() - 4096 ? i->second : nullptr; }
inline uint8_t *physPtr(Phys *p) { return (uint8_t *)(((uintptr_t)p->mem.data() + 4095) & ~(uintptr_t)4095); }
inline void *IOMalloc(size_t n) { mayBlock("IOMalloc"); return malloc(n); }
inline void IOFree(void *p, size_t) { mayBlock("IOFree"); free(p); }
class IOMemoryMap : public OSObject {
public:
    uint8_t *p = nullptr; uint64_t n = 0;
    uint64_t getVirtualAddress() const { return (uint64_t)(uintptr_t)p; }
    uint64_t getLength() const { return n; }
};
class IODeviceMemory : public OSObject {
public:
    uint64_t pa = 0, n = 0;
    static IODeviceMemory *withRange(uint64_t pa, uint64_t n) { auto *m = new IODeviceMemory; m->pa = pa; m->n = n; return m; }
    uint64_t getLength() const { return n; }
    IOMemoryMap *map(unsigned = 0) { Phys *f = physAt(pa); if (!f) return nullptr; auto *m = new IOMemoryMap; m->p = physPtr(f) + (pa - f->pa); m->n = n; return m; }
};
class IOBufferMemoryDescriptor : public OSObject {
public:
    Phys *f = nullptr; uint64_t n = 0;
    static IOBufferMemoryDescriptor *inTaskWithPhysicalMask(int, unsigned, uint64_t bytes, uint64_t) { mayBlock("an allocation"); auto *b = new IOBufferMemoryDescriptor; b->f = physNew(bytes); b->n = bytes; return b; }
    IOReturn prepare() { return kIOReturnSuccess; }
    IOReturn complete() { return kIOReturnSuccess; }
    void *getBytesNoCopy() { return physPtr(f); }
    uint64_t getLength() const { return n; }
    addr64_t getPhysicalSegment(uint64_t off, IOByteCount *len, unsigned) { if (len) *len = n - off; return f->pa + off; }
    IOMemoryMap *createMappingInTask(int, uint64_t, unsigned) { auto *m = new IOMemoryMap; m->p = physPtr(f); m->n = n; return m; }
};

// --- PCI device ---
enum { kIOPCIConfigDeviceID = 2, kIOPCIConfigBaseAddress0 = 0x10, kPCIPMCSPowerStateD0 = 0, kPCIPMCSPowerStateD3 = 3 };
class IOPCIDevice : public IOService {
public:
    uint16_t dev = 0; uint8_t *bar = nullptr; int d3 = 0;
    uint8_t configRead8(int) { return 0; }
    uint16_t configRead16(int r) { return r == kIOPCIConfigDeviceID ? dev : 0; }
    uint32_t configRead32(int) { return 0; }                                       // no OpRegion: the reports so far had no table either
    IOMemoryMap *mapDeviceMemoryWithRegister(int) { auto *m = new IOMemoryMap; m->p = bar; m->n = 16u << 20; return m; }
    IOReturn enablePCIPowerManagement(int st) { d3 = st; return kIOReturnSuccess; }
};

// --- boot-args, sysctls ---
template <class T> static bool PE_parse_boot_argn(const char *n, T *v, size_t) { auto i = sim().args.find(n); if (i == sim().args.end()) return false; *v = (T)i->second; return true; }
struct sysctl_oid; struct sysctl_req { int *newptr = nullptr; size_t newlen = sizeof(int); std::string *out = nullptr; int *oldInt = nullptr; };
struct sysctl_oid { const char *name; int *ptr; int (*fn)(sysctl_oid *, void *, int, sysctl_req *); };
#define OID_AUTO 0
#define CTLFLAG_RD 0
#define CTLFLAG_RW 0
#define CTLFLAG_LOCKED 0
#define CTLFLAG_ANYBODY 0
#define CTLTYPE_INT 0
#define CTLTYPE_STRING 0
#define SYSCTL_INT(p, nbr, n, a, ptr, v, d) sysctl_oid sysctl_##p##_##n = { #n, ptr, nullptr }
#define SYSCTL_PROC(p, nbr, n, a, x, y, f, t, d) sysctl_oid sysctl_##p##_##n = { #n, nullptr, f }
inline std::map<std::string, sysctl_oid *> &sysctls() { static std::map<std::string, sysctl_oid *> m; return m; }
inline void sysctl_register_oid(sysctl_oid *o) { sysctls()[o->name] = o; }
inline int SYSCTL_OUT(sysctl_req *r, const void *p, size_t n) { if (r->out) r->out->assign((const char *)p, strnlen((const char *)p, n)); if (r->oldInt && n == 4) memcpy(r->oldInt, p, 4); return 0; }
inline int SYSCTL_IN(sysctl_req *r, void *p, size_t n) { if (!r->newptr) return EINVAL; memcpy(p, r->newptr, n); return 0; }
inline int sysctl_handle_int(sysctl_oid *, int *v, int, sysctl_req *r) { if (r->oldInt) *r->oldInt = *v; if (r->newptr) *v = *r->newptr; return 0; }
inline int sysctlbyname(const char *n, void *p, size_t *len, void *, size_t) {
    if (!strcmp(n, "hw.memsize") && p && *len == 8) { *(uint64_t *)p = 16ull << 30; return 0; }
    return ENOENT;
}
// what the user does with sysctl -w and sysctl -n
inline int sysctlSet(const char *n, int v) { auto i = sysctls().find(n); if (i == sysctls().end()) return ENOENT; if (i->second->ptr) { *i->second->ptr = v; return 0; } sysctl_req r; r.newptr = &v; return i->second->fn(i->second, nullptr, 0, &r); }
inline std::string sysctlText(const char *n) { std::string s; sysctl_req r; r.out = &s; auto i = sysctls().find(n); if (i != sysctls().end() && i->second->fn) i->second->fn(i->second, nullptr, 0, &r); return s; }

// --- kext ---
typedef int kern_return_t; struct kmod_info_t {}; 
#define KERN_SUCCESS 0
#define KMOD_EXPLICIT_DECL(n, v, a, b) kmod_info_t kmod_info;

// --- IOGraphics and Apple's boot framebuffer ---
typedef void (*IOFBInterruptProc)(OSObject *, void *);
typedef struct IOPMPowerState { unsigned long version, capabilityFlags, outputPowerCharacter, inputPowerRequirement; unsigned long remaining[8]; } IOPMPowerState;
#ifndef kIOPMAckImplied
#define kIOPMAckImplied 0
#endif
#ifndef kIOPMPreventSystemSleep
#define kIOPMPreventSystemSleep 0x10
#endif
#ifndef kIOPMDeviceUsable
#define kIOPMDeviceUsable 0x8000
#endif
enum { kIOWSAA_Sleep_ = 4, kIOPMPowerStateVersion1 = 1, kIODDCBlockTypeEDID = 0, kIOFBNotifyWillPowerOff = 7, kIOFBNotifyDidPowerOn = 8 };
class IOUserClient;
class IOTimerEventSource;
class IOWorkLoop : public OSObject {
public:
    IOReturn addEventSource(IOTimerEventSource *) { fault("unmodelled HDMI timer"); return kIOReturnUnsupported; }
    void removeEventSource(IOTimerEventSource *) { fault("unmodelled HDMI timer"); }
};
class IOTimerEventSource : public OSObject {
public:
    static IOTimerEventSource *timerEventSource(OSObject *, void (*)(OSObject *, IOTimerEventSource *)) { fault("unmodelled HDMI timer"); return nullptr; }
    void setTimeoutUS(unsigned) { fault("unmodelled HDMI timer"); }
    void cancelTimeout() { fault("unmodelled HDMI timer"); }
};
class IOFramebuffer : public IOService {
public:
    IODeviceMemory *gop = nullptr; IOPixelInformation pix {}; unsigned long pmState = 2; int acks = 0;
    virtual IOService *probe(IOService *, SInt32 *) { return this; }
    virtual IOReturn newUserClient(task_t, void *, UInt32, IOUserClient **) { fault("unmodelled HDMI client"); return kIOReturnUnsupported; }
    virtual IOReturn enableController() { fault("unmodelled HDMI controller"); return kIOReturnUnsupported; }
    virtual bool isConsoleDevice() { return false; }
    virtual const char *getPixelFormats() { return nullptr; }
    virtual UInt64 getPixelFormatsForDisplayMode(IODisplayModeID, IOIndex) { return 0; }
    virtual IOReturn getStartupDisplayMode(IODisplayModeID *, IOIndex *) { return kIOReturnUnsupported; }
    virtual IOItemCount getConnectionCount() { return 1; }
    virtual IOReturn setGammaTable(UInt32, UInt32, UInt32, void *) { return kIOReturnUnsupported; }
    virtual IOReturn setGammaTable(UInt32, UInt32, UInt32, void *, bool) { return kIOReturnUnsupported; }
    virtual IOReturn setCLUTWithEntries(IOColorEntry *, UInt32, UInt32, IOOptionBits) { return kIOReturnUnsupported; }
    virtual IOReturn setApertureEnable(IOPixelAperture, IOOptionBits) { return kIOReturnUnsupported; }
    void handleEvent(unsigned) { fault("unmodelled HDMI notification"); }
    IOWorkLoop *getWorkLoop() { fault("unmodelled HDMI workloop"); return nullptr; }
    virtual bool start(IOService *p) { provider = p; return true; }
    virtual IODeviceMemory *getApertureRange(IOPixelAperture) { if (gop) gop->retain(); return gop; }
    virtual IODeviceMemory *getVRAMRange() { return IOFramebuffer::getApertureRange(kIOFBSystemAperture); }
    virtual IOItemCount getDisplayModeCount() { return 1; }
    virtual IOReturn getDisplayModes(IODisplayModeID *m) { *m = 1; return kIOReturnSuccess; }
    virtual IOReturn getCurrentDisplayMode(IODisplayModeID *m, IOIndex *d) { *m = 1; if (d) *d = 0; return kIOReturnSuccess; }
    virtual IOReturn setDisplayMode(IODisplayModeID, IOIndex) { return kIOReturnSuccess; }
    virtual IOReturn setStartupDisplayMode(IODisplayModeID, IOIndex) { return kIOReturnSuccess; }
    virtual IOReturn connectFlags(IOIndex, IODisplayModeID, IOOptionBits *f) { if (f) *f = 3; return kIOReturnSuccess; }
    virtual IOReturn getPixelInformation(IODisplayModeID, IOIndex, IOPixelAperture, IOPixelInformation *p) { *p = pix; return kIOReturnSuccess; }
    virtual IOReturn setPowerState(unsigned long s, IOService *) { mayBlock("setPowerState"); pmState = s; return kIOPMAckImplied; }
    virtual IOReturn powerStateWillChangeTo(IOPMPowerFlags, unsigned long, IOService *) { return kIOPMAckImplied; }
    virtual IOReturn registerPowerDriver(IOService *, IOPMPowerState *, unsigned long) { return kIOReturnSuccess; }
    void acknowledgeSetPowerState() { acks++; }
    virtual IOReturn setAttribute(IOSelect, uintptr_t) { return kIOReturnSuccess; }
    virtual IOReturn getAttribute(IOSelect, uintptr_t *) { return kIOReturnUnsupported; }
    virtual IOReturn setCursorImage(void *) { return kIOReturnUnsupported; }
    virtual IOReturn setCursorState(SInt32, SInt32, bool) { return kIOReturnUnsupported; }
    virtual bool hasDDCConnect(IOIndex) { return false; }
    virtual IOReturn getDDCBlock(IOIndex, UInt32, IOSelect, IOOptionBits, UInt8 *, IOByteCount *) { return kIOReturnUnsupported; }
    virtual IOReturn getAttributeForConnection(IOIndex, IOSelect, uintptr_t *) { return kIOReturnUnsupported; }
    virtual IOReturn setAttributeForConnection(IOIndex, IOSelect, uintptr_t) { return kIOReturnUnsupported; }
    virtual IOReturn registerForInterruptType(IOSelect, IOFBInterruptProc, OSObject *, void *, void **) { return kIOReturnUnsupported; }
    virtual IOReturn unregisterInterrupt(void *) { return kIOReturnUnsupported; }
    virtual IOReturn setInterruptState(void *, UInt32) { return kIOReturnUnsupported; }
    virtual IOReturn getTimingInfoForDisplayMode(IODisplayModeID, IOTimingInformation *) { return kIOReturnUnsupported; }
    virtual IOReturn getAppleSense(IOIndex, UInt32 *, UInt32 *, UInt32 *, UInt32 *) { return kIOReturnUnsupported; }
    virtual IOReturn getInformationForDisplayMode(IODisplayModeID, IODisplayModeInformation *i) { memset(i, 0, sizeof *i); i->nominalWidth = pix.activeWidth; i->nominalHeight = pix.activeHeight; return kIOReturnSuccess; }
    // a 32 x 32 arrow, premultiplied nowhere: only its size and that it is not empty matter
    bool convertCursorImage(void *img, IOHardwareCursorDescriptor *, IOHardwareCursorInfo *c) {
        c->cursorWidth = c->cursorHeight = 32; auto *p = (uint32_t *)c->hardwareCursorData;
        for (int i = 0; i < 32 * 32; i++) p[i] = 0xff000000u | (uint32_t)(uintptr_t)img;
        return true;
    }
};

class IONDRVFramebuffer : public IOFramebuffer {};
