// SPDX-License-Identifier: MIT
/*
 * The flight recorder's kernel side (shim/include/xg_box.h). Nothing here exists without the boot-arg xegfxbox:
 *   1  a sample ten times a second, for tools/xgbox.c to write to the disk
 *   2  also a panic when that program is still there and has not come for 60 s. A frozen Mac is lost anyway, and if its kernel is
 *      still alive this leaves a report that says so and what was going on. One with no report after two minutes has no
 *      processor left that takes a timer.
 * debug.xegfx_box: reads as text, one line per sample, oldest first. The program (root) writes what it is about to do: 1
 * write to the disk, 2 wait for its next turn; 0 is goodbye.
 * The sampling takes no lock of the driver, does not wake the GPU and waits for nothing: it must outlive what it looks at.
 */
#include <IOKit/IOLib.h>
#include <kern/clock.h>
#include <kern/thread_call.h>
#include <pexpert/pexpert.h>
#include <string.h>
#include <sys/errno.h>
#include <sys/proc.h>
#include <sys/sysctl.h>
#include "xg_box.h"
#include "xg_i915.h"

extern "C" {
extern unsigned int xg_pci_irqs, xg_pci_handled;
extern unsigned long long xg_eb_calls;
void xg_log_tail(char *b, unsigned long n);	/* xg_kext.cpp */
}

static struct xg_box gBox;
static IOSimpleLock *gBoxLock;
static thread_call_t gBoxCall;
static int gBoxMode, gBoxPhase, gBoxPid;
static volatile unsigned long long gBoxBeat;
static bool gBoxTherm, gBoxPc, gBoxPcDeep, gBoxSaid;
static int gBoxTjMax = 100;

static inline unsigned long long
box_msr(unsigned int r)
{
	unsigned int lo, hi;

	__asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(r));
	return ((unsigned long long)hi << 32 | lo);
}

static inline void
box_cpuid(unsigned int leaf, unsigned int r[4])
{
	__asm__ volatile("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(leaf), "c"(0));
}

static unsigned long long
box_ms(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return (ns / 1000000);
}

/* a register that is not there stops the machine, so only processors known to have them are asked (Linux turbostat's table).
 * The instruction gives the real model, also where OpenCore tells macOS another one */
static void
box_cpu(void)
{
	unsigned int r[4], m;

	box_cpuid(0, r);
	if (r[1] != 0x756e6547)		/* "Genu" */
		return;
	const unsigned int top = r[0];
	box_cpuid(1, r);
	if (((r[0] >> 8) & 15) != 6 || (r[2] & (1u << 31)))	/* family 6, and not a virtual machine */
		return;
	m = ((r[0] >> 4) & 15) | ((r[0] >> 12) & 0xf0);
	if (top >= 6) {
		box_cpuid(6, r);
		gBoxTherm = (r[0] & (1u << 6)) != 0;	/* IA32_PACKAGE_THERM_STATUS */
	}
	switch (m) {
	case 0x8c: case 0x8d:				/* Tiger Lake */
	case 0x97: case 0x9a:				/* Alder Lake */
	case 0xb7: case 0xba: case 0xbf:		/* Raptor Lake */
		gBoxPcDeep = true;
		[[fallthrough]];
	case 0xa7:					/* Rocket Lake */
		gBoxPc = true;
		gBoxTjMax = (int)((box_msr(0x1a2) >> 16) & 0xff);
		break;
	default:
		break;
	}
}

static void
box_take(void)
{
	static const unsigned int pc[5] = { 0x60d, 0x3f8, 0x3f9, 0x630, 0x632 };
	struct xg_box_sample s;
	struct xg_i915_peek p;

	bzero(&s, sizeof(s));
	bzero(&p, sizeof(p));
	s.ms = box_ms();
	s.irqs = xg_pci_irqs;
	s.handled = xg_pci_handled;
	s.submits = (unsigned int)xg_eb_calls;
	xg_i915_peek(&p);
	s.users = p.users;
	s.exec = p.exec;
	s.g2h = p.g2h;
	s.mhz = p.mhz;
	s.awake = p.awake != 0;
	s.down = p.down != 0;
	s.resets = p.resets;
	s.temp = -1;
	if (gBoxTherm) {
		const unsigned long long t = box_msr(0x1b1);

		s.temp = (signed char)(gBoxTjMax - (int)((t >> 16) & 0x7f));
		s.hot = (t & 5) != 0;	/* at its limit, or told to slow down from outside */
	}
	for (int i = 0; i < 5; i++)
		s.pc[i] = gBoxPc && (i < 3 || gBoxPcDeep) ? box_msr(pc[i]) : ~0ull;
	s.tsc = __builtin_ia32_rdtsc();
	IOInterruptState is = IOSimpleLockLockDisableInterrupt(gBoxLock);
	xg_box_add(&gBox, &s);
	IOSimpleLockUnlockEnableInterrupt(gBoxLock, is);
}

/* the newest `last` samples as text; the length without the end */
static size_t
box_text(char *b, size_t n, unsigned int last)
{
	unsigned long long i, end;
	size_t at = 0;

	b[0] = 0;
	end = __atomic_load_n(&gBox.n, __ATOMIC_ACQUIRE);
	i = end > last ? end - last + 1 : 2;
	for (; i <= end && at + XG_BOX_LINE < n; i++) {
		struct xg_box_sample s, p;
		const struct xg_box_sample *a, *z;

		IOInterruptState is = IOSimpleLockLockDisableInterrupt(gBoxLock);
		z = xg_box_get(&gBox, i - 1);
		a = xg_box_get(&gBox, i);
		if (z && a) {
			p = *z;
			s = *a;
		}
		IOSimpleLockUnlockEnableInterrupt(gBoxLock, is);
		if (z && a)
			at += (size_t)snprintf(b + at, n - at, XG_BOX_FMT, XG_BOX_ARGS(&s, &p));
	}
	return (at < n ? at : n - 1);
}

static const char *
box_phase(void)
{
	switch (gBoxPhase) {
	case 1: return ("writing to the disk");
	default: return ("waiting for its next turn");
	}
}

/* a program that died or was stopped by somebody has not come either, and that is no freeze */
static bool
box_there(void)
{
	char n[32] = "";

	proc_name(gBoxPid, n, sizeof(n));
	return (strncmp(n, "xgbox", sizeof(n)) == 0);
}

static void
box_fire(thread_call_param_t, thread_call_param_t)
{
	uint64_t dl;

	box_take();
	if (xg_box_gone(box_ms(), gBoxBeat) && !gBoxSaid) {
		static char t[6 * XG_BOX_LINE], tail[600];

		gBoxSaid = true;
		if (!box_there()) {
			gBoxBeat = 0;
			IOLog("XeGfx: box: the recorder is gone without a goodbye\n");
			goto again;
		}
		box_text(t, sizeof(t), 5);
		xg_log_tail(tail, sizeof(tail));
		if (gBoxMode == 2)
			panic("XeGfx box: the Mac is frozen with its kernel alive: the recorder has not come for 60 s, it was %s\n%s"
			    "--- last driver log ---\n%s", box_phase(), t, tail);
		IOLog("XeGfx: box: the recorder has not come for 60 s, it was %s\n", box_phase());
	}
again:
	clock_interval_to_deadline(XG_BOX_TICK_MS, NSEC_PER_MSEC, &dl);
	thread_call_enter_delayed(gBoxCall, dl);
}

static int
xegfx_box_sysctl(struct sysctl_oid *, void *, int, struct sysctl_req *req)
{
	int err = 0;

	if (req->oldptr) {
		const size_t n = 128 * XG_BOX_LINE;
		char *b = (char *)IOMalloc(n);

		if (!b)
			return (ENOMEM);
		err = SYSCTL_OUT(req, b, box_text(b, n, 127) + 1);
		IOFree(b, n);
	} else {
		err = SYSCTL_OUT(req, nullptr, 128 * XG_BOX_LINE);
	}
	if (err || !req->newptr)
		return (err);
	int v = 0;
	if ((err = SYSCTL_IN(req, &v, sizeof(v))) != 0)
		return (err);
	if (v < 0 || v > 2)
		return (EINVAL);
	gBoxPhase = v;
	gBoxPid = proc_selfpid();
	gBoxBeat = v ? box_ms() : 0;
	gBoxSaid = false;
	return (0);
}
SYSCTL_PROC(_debug, OID_AUTO, xegfx_box, CTLTYPE_STRING | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0, xegfx_box_sysctl, "A",
    "the flight recorder's samples (boot-arg xegfxbox)");

/* true when it records: the kext must stay then */
bool
xg_box_start(void)
{
	int v = 0;
	uint64_t dl;

	if (!PE_parse_boot_argn("xegfxbox", &v, sizeof(v)) || v < 1 || v > 2)
		return (false);
	gBoxLock = IOSimpleLockAlloc();
	gBoxCall = thread_call_allocate(box_fire, nullptr);
	if (!gBoxLock || !gBoxCall)
		return (false);
	gBoxMode = v;
	box_cpu();
	sysctl_register_oid(&sysctl__debug_xegfx_box);
	IOLog("XeGfx: box: recording%s\n", v == 2 ? ", and a panic if the Mac freezes with its kernel alive" : "");
	clock_interval_to_deadline(XG_BOX_TICK_MS, NSEC_PER_MSEC, &dl);
	thread_call_enter_delayed(gBoxCall, dl);
	return (true);
}
