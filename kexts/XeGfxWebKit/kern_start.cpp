// XeGfxWebKit: lets Safari's graphics process (com.apple.WebKit.GPU) map XeGfx's Metal plugin, so Safari has the
// Intel GPU for WebGL and the XeGfx video decoder. Its sandbox reads /Library/GPUBundles but maps code only from the
// sealed system and the cryptexes; NVMTLDriverXe and its libraries are refused with "deny file-map-executable".
//
// Port of WhateverXe's kern_xe_data_access.cpp and kern_xe_data_policy.hpp (Copyright (c) 2026 b00t0x,
// BSD-3-Clause), reduced to the executable map: Sandbox.kext's _hook_file_check_mmap is routed, and a map the sandbox
// refused is admitted only when (1) it is a private read+execute or execute map, (2) the file is one of XeGfx's own
// images listed below, and (3) the process is com.apple.WebKit.GPU by its kernel code-signing state (platform binary,
// valid signature). Every other answer, AMFI's and maxprot included, is left as the sandbox gave it.
// Optional and separate from the driver (which has no Lilu dependency). Boot-args: -xegfxwebkitoff, -xegfxwebkitdbg.
#include <Headers/plugin_start.hpp>
#include <Headers/kern_api.hpp>
#include <IOKit/IORegistryEntry.h>
#include <libkern/OSAtomic.h>
#include <string.h>

namespace {
const char *paths[] {"/System/Library/Extensions/Sandbox.kext/Contents/MacOS/Sandbox"};
KernelPatcher::KextInfo sandbox {"com.apple.security.sandbox", paths, arrsize(paths), {true}, {},
	KernelPatcher::KextInfo::Unloaded};
void *(*currentProcess)();
void *(*fileVnode)(void *);
int (*getPath)(void *, char *, int *);
const char *(*signingIdentity)(void *);
int (*platformBinary)(void *);
int (*signatureValid)(void *);
using Map = int (*)(void *, void *, void *, int, int, uint64_t, int *);
Map originalMap;
bool enabled, ready, seen;
volatile SInt32 grants;

// XeGfx's images, exact names (no patterns): the plugin, the AIR runtime it loads, and the Vulkan stack it opens
bool inList(const char *path, const char *dir, const char *const *names, size_t n) {
	const size_t l = strlen(dir);
	if (strncmp(path, dir, l)) return false;
	for (size_t i = 0; i < n; i++)
		if (!strcmp(path + l, names[i])) return true;
	return false;
}
bool xegfxImage(const char *path) {
	// vn_getpath may give the Data volume's mount rather than its firmlink
	constexpr const char data[] = "/System/Volumes/Data";
	if (!strncmp(path, data, sizeof(data) - 1)) path += sizeof(data) - 1;
	static const char *const plugin[] {"NVMTLDriverXe", "air-runtime/libLLVM.dylib", "air-runtime/libzstd.1.dylib"};
	static const char *const vulkan[] {"libvulkan.dylib", "libvulkan_intel.dylib", "libdrm.2.dylib",
		"libnvmtl_translate.dylib", "libnmxvt.dylib"};
	return inList(path, "/Library/GPUBundles/NVMTLDriverXe.bundle/Contents/MacOS/", plugin, arrsize(plugin)) ||
		inList(path, "/Library/GPUBundles/nvmtl-xe/", vulkan, arrsize(vulkan));
}
bool executeOnly(int prot, int flags) {
	return (prot == 4 || prot == 5) && (flags & 3) == 2;   // X or RX, MAP_PRIVATE
}
// identity from the running process's code-signing state, never a name or a path
bool webKitGPU() {
	auto p = currentProcess();
	if (!p) return false;
	const char *id = signingIdentity(p);
	return platformBinary(p) != 0 && signatureValid(p) != 0 && id && !strcmp(id, "com.apple.WebKit.GPU");
}
int checkMap(void *cred, void *file, void *label, int prot, int flags, uint64_t offset, int *maxprot) {
	const int result = originalMap(cred, file, label, prot, flags, offset, maxprot);
	if (result != 1 || !ready || !executeOnly(prot, flags)) return result;
	void *vnode = fileVnode(file);
	if (!vnode) return result;
	char path[1024];
	int length = sizeof(path);
	// vn_getpath does not enter the filesystem; never reopen a path in a MAC hook
	if (getPath(vnode, path, &length) || !xegfxImage(path) || !webKitGPU()) return result;
	if (OSIncrementAtomic(&grants) < 8) SYSLOG("xwk", "WebKit.GPU executable map admitted: %s", path);
	return 0;
}

void processKext(KernelPatcher &p, size_t index, mach_vm_address_t address, size_t size) {
	if (seen || index != sandbox.loadIndex) return;
	seen = true;
	if (!enabled) return;
	const auto map = p.solveSymbol<mach_vm_address_t>(index, "_hook_file_check_mmap", address, size);
	p.clearError();
	// the native prologue (as WhateverXe checks it): position independent, so no CALL or RIP-relative instruction
	// is relocated into Lilu's trampoline; any other prologue is left alone
	const uint8_t mapPrefix[] {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x53,0x48,0x81,0xec};
	const bool known = size >= 32 && map >= address && map - address <= size - 32 &&
		!memcmp(reinterpret_cast<void *>(map), mapPrefix, sizeof(mapPrefix));
	if (known) {
		KernelPatcher::RouteRequest route {"_hook_file_check_mmap", checkMap, originalMap};
		ready = p.routeMultiple(index, &route, 1, address, size);
		p.clearError();
	}
	IORegistryEntry::getRegistryRoot()->setProperty("XeGfxWebKit", ready);
	SYSLOG("xwk", "sandbox map hook: symbol %d prologue %d ready %d", map != 0, known, ready);
}

// Sandbox.kext is in the boot collection, loaded before any plugin: Lilu's Loaded flag should deliver it; if it does
// not, find it in the kernel's kmod list as WhateverXe does (same traversal as Lilu, then Lilu's image machinery)
void processLoaded(KernelPatcher &p) {
	if (seen || sandbox.loadIndex == KernelPatcher::KextInfo::Unloaded) return;
	auto list = reinterpret_cast<kmod_info_t **>(p.solveSymbol(KernelPatcher::KernelID, "_kmod"));
	p.clearError();
	if (!list) return;
	for (auto m = *list; m; m = m->next) {
		if (strncmp(m->name, sandbox.id, KMOD_MAX_NAME)) continue;
		if (!m->address || m->size < 32) return;
		const auto size = p.updateRunningInfo(sandbox.loadIndex, m->address, m->size);
		const bool ok = p.getError() == KernelPatcher::Error::NoError;
		p.clearError();
		if (ok) processKext(p, sandbox.loadIndex, m->address, size);
		return;
	}
}

void processKernel(KernelPatcher &p) {
	const auto v = getKernelVersion();
	if (v < KernelVersion::BigSur || v > KernelVersion::Tahoe) return;
#define SOLVE(var, sym) var = reinterpret_cast<decltype(var)>(p.solveSymbol(KernelPatcher::KernelID, sym)); p.clearError()
	SOLVE(currentProcess, "_current_proc");
	SOLVE(fileVnode, "_fg_get_vnode");
	SOLVE(getPath, "_vn_getpath");
	SOLVE(signingIdentity, "_csproc_get_identity");
	SOLVE(platformBinary, "_csproc_get_platform_binary");
	SOLVE(signatureValid, "_cs_valid");
#undef SOLVE
	enabled = currentProcess && fileVnode && getPath && signingIdentity && platformBinary && signatureValid;
	IORegistryEntry::getRegistryRoot()->setProperty("XeGfxWebKitSymbols", enabled);
}
}

static const char *bootargOff[] {"-xegfxwebkitoff"};
static const char *bootargDebug[] {"-xegfxwebkitdbg"};

PluginConfiguration ADDPR(config) {
	xStringify(PRODUCT_NAME),
	parseModuleVersion(xStringify(MODULE_VERSION)),
	LiluAPI::AllowNormal,
	bootargOff,
	arrsize(bootargOff),
	bootargDebug,
	arrsize(bootargDebug),
	nullptr,
	0,
	KernelVersion::BigSur,
	KernelVersion::Tahoe,
	[]() {
		lilu.onPatcherLoadForce([](void *, KernelPatcher &p) { processKernel(p); });
		lilu.onKextLoadForce(&sandbox, 1, [](void *, KernelPatcher &p, size_t i, mach_vm_address_t a, size_t s) {
			if (i == sandbox.loadIndex) processKext(p, i, a, s);
			else processLoaded(p);
		});
	},
};
