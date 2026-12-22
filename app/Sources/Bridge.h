// Raw CPUID: sysctl's machdep.cpu.* can be the fake CPU that OpenCore shows to macOS. The instruction is not changed by it.
#include <cpuid.h>
#include <stdint.h>
static inline uint32_t xs_cpuid(uint32_t leaf, uint32_t sub, int reg) {
    uint32_t r[4] = {0, 0, 0, 0};
    if (leaf > __get_cpuid_max(0, 0)) return 0;
    __cpuid_count(leaf, sub, r[0], r[1], r[2], r[3]);
    return r[reg & 3];
}
extern int csr_get_active_config(uint32_t *config);

// One temperature from the SMC (VirtualSMC on a hackintosh), read only. Returns -1 when the key does not exist.
#include <IOKit/IOKitLib.h>
#include <string.h>
typedef struct { uint32_t key; uint8_t vers[8]; uint8_t limit[16]; uint32_t size, type; uint8_t attr, pad[3]; uint8_t result, status, cmd; uint32_t data32; uint8_t bytes[32]; } xs_smc_t;
_Static_assert(sizeof(xs_smc_t) == 80, "AppleSMC's structure");
static inline double xs_smc_temp(const char *k) {
    static io_connect_t c;
    if (!c) { io_service_t s = IOServiceGetMatchingService(0, IOServiceMatching("AppleSMC")); if (!s) return -1;
        kern_return_t r = IOServiceOpen(s, mach_task_self(), 0, &c); IOObjectRelease(s); if (r) { c = 0; return -1; } }
    xs_smc_t in, out; size_t n = sizeof out;
    memset(&in, 0, sizeof in); memset(&out, 0, sizeof out);
    in.key = (uint32_t)(uint8_t)k[0] << 24 | (uint32_t)(uint8_t)k[1] << 16 | (uint32_t)(uint8_t)k[2] << 8 | (uint8_t)k[3]; in.cmd = 9;
    if (IOConnectCallStructMethod(c, 2, &in, sizeof in, &out, &n) || out.result) return -1;
    uint32_t type = out.type, size = out.size; in.size = size; in.cmd = 5; n = sizeof out;
    if (IOConnectCallStructMethod(c, 2, &in, sizeof in, &out, &n) || out.result) return -1;
    if (type == 0x73703738 && size == 2) return (int16_t)(out.bytes[0] << 8 | out.bytes[1]) / 256.0;       // sp78
    if (type == 0x666c7420 && size == 4) { float f; memcpy(&f, out.bytes, 4); return f; }                  // flt
    return -1;
}
