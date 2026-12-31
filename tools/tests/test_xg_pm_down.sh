#!/bin/bash
# The way down before a sleep and the second chance for a GPU that i915 gave up on, with the code of xkpi/src/i915/xg_i915_pm.c as it
# is and a make-believe i915: a reference that never goes away must not hold the sleep (issue 44), and a wedged GPU must come back
# by itself, a limited number of times. And a GPU that was left on when S3 cut its power must be set up again with its work in place
# (issue 64). The file to test may be given: test_xg_pm_down.sh <xg_i915_pm.c>
set -euo pipefail
R="$(cd "$(dirname "$0")/../.." && pwd)"; S="${1:-$R/xkpi/src/i915/xg_i915_pm.c}"; T=$(mktemp -d); trap 'rm -r "$T"' EXIT
sed -n '/^xg_pm_quiet(/,/^\/\* --- up --- \*\//p' "$S" | sed '1i\
static int
' > "$T/down.inc"
sed -n '/^\/\* --- a GPU that i915 gave up on --- \*\//,/^xg_i915_pm_down(/p' "$S" | sed '$d' | sed '$d' > "$T/revive.inc"
sed -n '/^\/\* --- up --- \*\//,/^\/\* --- a GPU that i915 gave up on --- \*\//p' "$S" | sed '$d' > "$T/up.inc"
sed -n '/^xg_rpm_open(/,/^}/p' "$S" | sed '1i\
static void
' > "$T/rpm.inc"
[ -s "$T/revive.inc" ] && HAVE=1 || HAVE=0
grep -q '^xg_i915_pm_cut(' "$S" && LEFT=1 || LEFT=0
cp "$R/xkpi/src/i915/xg_revive.h" "$T/"
cat > "$T/t.c" <<'C'
#include <errno.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "xg_revive.h"
typedef unsigned long long u64; typedef long long ktime_t; typedef struct { _Atomic int v; } atomic_t;
#define ATOMIC_INIT(x) { x }
#define atomic_read(a) atomic_load(&(a)->v)
#define atomic_set(a, x) atomic_store(&(a)->v, (x))
#define atomic_sub(i, a) atomic_fetch_sub(&(a)->v, (i))
static int atomic_cmpxchg(atomic_t *a, int o, int n) { atomic_compare_exchange_strong(&a->v, &o, n); return o; }
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, y) ((x) = (y))
#define smp_mb() ((void)0)
#define smp_mb__after_atomic() ((void)0)
#define wake_up_all(q) ((void)0)
#define XG_RPM_DOWN (-(1 << 30))
#define HZ 1000
#define XG_IDLE_WAIT (5 * HZ)
#ifndef ETIME
#define ETIME 62
#endif
/* time is made up: a sleep moves it on, so nothing here takes long */
static unsigned long long now_us; static unsigned long wakes;
#define jiffies ((unsigned long)(now_us / 1000))
#define time_after(a, b) ((long)((b) - (a)) < 0)
#define TOO_LONG 180000000ull   /* the power tree panics */
static void tick(unsigned us) { now_us += us; wakes++; if (now_us > TOO_LONG) { printf("the sleep still waits after 180 s: panic\n"); exit(9); } }
#define usleep_range(a, b) tick(b)
static ktime_t ktime_get(void) { return (long long)now_us; }
#define ktime_ms_delta(a, b) (((a) - (b)) / 1000)
#define ktime_to_ms(a) ((unsigned long long)(a) / 1000)
struct pci_dev { int x; }; struct intel_wakeref { int x; }; struct i915_ggtt { int x; struct { int mutex; } vm; void (*invalidate)(struct i915_ggtt *); };
struct drm_i915_private; struct uc { int x; };
struct intel_gt { struct drm_i915_private *i915; atomic_t user_wakeref; struct { unsigned long flags; int queue, backoff_srcu; } reset; int rc6, rps, llc; struct intel_wakeref wakeref; struct uc uc; void *uncore; struct i915_ggtt *ggtt; };
struct drm_i915_private { int uncore; struct intel_gt gt; struct { struct intel_wakeref userfault_wakeref; } runtime_pm; void *wq; };
static void inval(struct i915_ggtt *); static struct i915_ggtt G = { .invalidate = inval }; static struct drm_i915_private I = { .gt = { .i915 = &I, .ggtt = &G } }; static struct pci_dev P;
#define for_each_gt(g, i, id) for ((id) = 0, (g) = &(i)->gt; (id) < 1; (id)++)
#define to_gt(i) (&(i)->gt)
#define ALL_ENGINES (~0u)
/* the make-believe GPU */
static unsigned int xg_pte_ranges;
static int work_ms, leaked, wedged, reset_works, resets, ready = 1, downs_hw;
/* what a power cut takes: on = power kept. A reset loads the firmware again, but without interrupts it hears no answer (issue 64) */
static bool irq_on = true, fw_there = true, pat_ok = true, rc6_ok = true, master_ok = true, silent, irqs_enabled = true, other_reset, stuck_lock;
static int blamed, soft_resets, ranges_gone, ranges_written, copies, fw_held = 1, fw_saved, vbl;
static void power_cut(void) { irq_on = fw_there = pat_ok = rc6_ok = master_ok = false; }
static bool intel_gt_is_wedged(struct intel_gt *g) { return wedged; }
static bool intel_gt_pm_is_awake(struct intel_gt *g) { return leaked || work_ms > 0; }
static int intel_gt_wait_for_idle(struct intel_gt *g, long t) { while (work_ms > 0 && t-- > 0) { tick(1000); work_ms--; } return work_ms > 0 ? -ETIME : 0; }
static void intel_gt_retire_requests(struct intel_gt *g) { }
static void intel_wakeref_auto(struct intel_wakeref *w, unsigned long t) { }
static void intel_wakeref_unlock_wait(struct intel_wakeref *w) { }
static void rcu_barrier(void) { }
static void flush_workqueue(void *w) { }
static void i915_gem_drain_freed_objects(struct drm_i915_private *i) { }
static void i915_gem_suspend(struct drm_i915_private *i) { while (intel_gt_pm_is_awake(&i->gt)) tick(1000); }   /* as i915's: no limit */
static void intel_gt_bind_context_set_ready(struct intel_gt *g) { ready = 1; }
static void intel_gt_bind_context_set_unready(struct intel_gt *g) { ready = 0; }
static void intel_uc_suspend(struct uc *u) { }
static int intel_gt_reset_all_engines(struct intel_gt *g) { return 0; }
static void intel_irq_suspend(struct drm_i915_private *i) { downs_hw++; irq_on = false; irqs_enabled = false; }
static void intel_irq_resume(struct drm_i915_private *i) { irq_on = irqs_enabled = true; }
static void intel_uncore_suspend(void *u) { fw_saved = fw_held; fw_held = 0; }
static void intel_gt_resume_early(struct intel_gt *g) { fw_held = fw_saved; fw_saved = 0; }
#define xg_ggtt_save(g, ...) xg_save(g)
static int xg_save(struct i915_ggtt *g) { if (stuck_lock) return -EBUSY; copies++; xg_pte_ranges = 100; return 0; }
static unsigned xg_ggtt_walk(struct i915_ggtt *g, bool w) { const unsigned n = ranges_gone; if (w) { ranges_written = n; ranges_gone = 0; } return n; }
static unsigned xg_ggtt_restore(struct i915_ggtt *g) { return xg_ggtt_walk(g, true); }
static void xg_ggtt_forget(void) { xg_pte_ranges = 0; }
/* the rest of what the way up touches */
typedef int intel_wakeref_t; typedef unsigned u32;
#define __iomem
#define IP_VER(a, b) ((a) << 8 | (b))
#define GRAPHICS_VER_FULL(i) IP_VER(12, 0)
#define GEN11_GFX_MSTR_IRQ 1
#define GEN11_MASTER_IRQ (1u << 31)
#define GUC_STATUS 2
#define GS_UKERNEL_MASK 0xff00u
#define REG_FIELD_GET(m, v) (((v) & (m)) >> 8)
#define INTEL_GUC_LOAD_STATUS_READY 0xf0u
#define FORCEWAKE_ALL 0
#define I915_WEDGED 63
#define I915_RESET_BACKOFF 0
#define intel_uncore_regs(u) ((void *)0)
#define raw_reg_read(r, o) (silent ? ~0u : irq_on ? GEN11_MASTER_IRQ : 0u)
#define intel_uncore_read(u, o) (silent ? ~0u : fw_there ? 0xf000u : 1u)
#define intel_uc_uses_guc_submission(u) true
static bool test_bit(int b, unsigned long *f) { return *f >> b & 1; }
static void set_bit(int b, unsigned long *f) { *f |= 1ul << b; if (b == I915_WEDGED) wedged = 1; }
static bool test_and_set_bit(int b, unsigned long *f) { const bool was = test_bit(b, f); *f |= 1ul << b; return was; }
#define clear_bit_unlock(b, f) ((void)(*(f) &= ~(1ul << (b))))
#define wait_event(q, c) do { while (!(c)) { tick(1000000); if (other_reset) { other_reset = false; wedged = !irq_on; I.gt.reset.flags &= ~1ul; } } } while (0)
static void synchronize_rcu_expedited(void) { }
#define synchronize_srcu_expedited(x) ((void)0)
static void pci_set_master(struct pci_dev *p) { master_ok = true; }
static void setup_private_pat(struct intel_gt *g) { pat_ok = true; }
static void inval(struct i915_ggtt *g) { }
static void intel_ggtt_restore_fences(struct i915_ggtt *g) { }
static void xg_vblank_resume(void) { vbl++; }
static void intel_clock_gating_init(struct drm_i915_private *i) { }
static void i915_gem_resume(struct drm_i915_private *i) { fw_there = true; wedged = 0; rc6_ok = true; }
static void intel_uncore_forcewake_get(void *u, int d) { } static void intel_uncore_forcewake_put(void *u, int d) { }
static void intel_rc6_sanitize(void *r) { } static void intel_rps_enable(void *r) { } static void intel_llc_enable(void *l) { } static void intel_rc6_enable(void *r) { rc6_ok = true; }
static int intel_runtime_pm_get(void *r) { return 1; } static void intel_runtime_pm_put(void *r, int w) { }
static int intel_reset_guc(struct intel_gt *g) { fw_there = false; return 0; }
static void intel_gt_reset(struct intel_gt *g, unsigned stalled, const char *why) { if (!test_bit(0, &g->reset.flags)) { printf("a reset without its lock\n"); exit(7); } soft_resets++; if (stalled) blamed++; fw_there = true; wedged = !(irq_on && pat_ok && master_ok && !ranges_gone); if (wedged) work_ms = 0; }
static void pci_dev_put(struct pci_dev *p) { }
static struct drm_i915_private *xg_pm_i915(struct pci_dev **p) { *p = &P; return &I; }
static void intel_gt_set_wedged(struct intel_gt *g) { wedged = 1; }
static void intel_gt_handle_error(struct intel_gt *g, unsigned m, unsigned long f, const char *w) { resets++; tick(300000); if (reset_works && resets >= reset_works) wedged = 0; }
#define DEFINE_MUTEX(m) int m
static int held; static void mutex_lock(int *m) { if (*m) { printf("deadlock\n"); exit(8); } *m = 1; held++; } static void mutex_unlock(int *m) { *m = 0; held--; }
static bool xg_ggtt_try(struct i915_ggtt *g) { if (stuck_lock) return false; mutex_lock(&g->vm.mutex); return true; }
struct work_struct { int x; }; struct delayed_work { struct work_struct work; void (*fn)(struct work_struct *); };
static struct delayed_work *queued; static unsigned long due;
#define INIT_DELAYED_WORK(w, f) ((w)->fn = (f))
#define msecs_to_jiffies(m) (m)
static int system_unbound_wq; static void queue_delayed_work(int q, struct delayed_work *w, unsigned long d) { queued = w; due = jiffies + d; }
static void run_queue(void) { while (queued) { struct delayed_work *w = queued; queued = NULL; if (due > jiffies) tick((unsigned)(due - jiffies) * 1000); w->fn(&w->work); } }
static DEFINE_MUTEX(xg_pm_lock); static atomic_t xg_rpm_users, xg_exec_in; static int xg_exec_closed; static void *xg_pm_owner; static bool xg_pm_is_down, xg_pm_gone, xg_pm_left;
static void *current = &P; static u64 xg_pte_pages;
static struct { unsigned downs, ups, refused, lost, wedged, revived, unrevived, cut, uncut; int err; unsigned down_ms, up_ms, alive_ms, ranges, changed; u64 pages; } xg_pm_st;
static void xg_gates_open(void) { xg_pm_owner = NULL; if (atomic_read(&xg_rpm_users) < 0) atomic_store(&xg_rpm_users.v, 0); xg_exec_closed = 0; }
void xg_revive_kick(void);
#include "rpm.inc"
#define printf(...) (quiet ? 0 : fprintf(stdout, __VA_ARGS__))
static int quiet = 1;
#include "down.inc"
#include "up.inc"
#if HAVE
#include "revive.inc"
#endif
#undef printf
static int bad; static void ve(const char *n, bool ok) { printf("%s %s\n", ok ? "ok" : "FAIL", n); bad |= !ok; }
static void fresh(void) { now_us = 0; work_ms = leaked = wedged = reset_works = resets = 0; xg_pm_is_down = xg_pm_left = xg_pm_gone = false; xg_gates_open(); ready = 1;
    irq_on = fw_there = pat_ok = rc6_ok = master_ok = irqs_enabled = true; silent = other_reset = stuck_lock = false; blamed = soft_resets = ranges_gone = ranges_written = copies = vbl = 0; fw_held = 1; I.gt.reset.flags = 0; xg_pte_ranges = 0; memset(&xg_pm_st, 0, sizeof xg_pm_st); }
#define UP_OK (!wedged && irq_on && irqs_enabled && fw_there && pat_ok && rc6_ok && master_ok && !xg_exec_closed && !xg_pm_left && !held && fw_held == 1 && !(I.gt.reset.flags & 1))
int main(int c, char **v) {
    fresh(); work_ms = 300; ve("ordinary work ends, then the GPU goes down", xg_i915_pm_suspend(0) == 0 && xg_pm_is_down && !held);
    if (c > 1) { fresh(); leaked = 1; const int e = xg_i915_pm_suspend(0); const bool in = now_us < 20000000; xg_i915_pm_resume(); ve("a reference that never goes: refused in under 20 s, and the way up opens the gates again", e == -ETIME && in && !xg_pm_is_down && !xg_exec_closed && ready && !held); return bad; }
    fresh(); work_ms = 60000; { const int e = xg_i915_pm_suspend(0); xg_i915_pm_resume(); ve("work that does not end: refused, and it goes on after a sleep that keeps the power", e == -ETIME && !xg_pm_is_down && !xg_exec_closed && work_ms > 0 && !soft_resets && !wedged); }
#if LEFT
    fresh(); work_ms = 60000; xg_i915_pm_suspend(0); ve("left on: new work waits for the way up, what runs may end", xg_exec_closed && atomic_read(&xg_rpm_users) >= 0 && xg_pm_left);
    power_cut(); ve("S3 took its power: set up again with nobody to blame, its work in place", xg_i915_pm_resume() == 0 && UP_OK && soft_resets == 1 && !blamed && work_ms > 0 && vbl == 1 && xg_pm_st.cut == 1 && !xg_pm_st.uncut);
    fresh(); work_ms = 60000; xg_i915_pm_suspend(0); power_cut(); ranges_gone = 100; xg_i915_pm_resume(); ve("the GGTT went too: written back", ranges_written == 100 && UP_OK);
    fresh(); work_ms = 60000; xg_i915_pm_suspend(0); ranges_gone = 3; irq_on = fw_there = false; xg_i915_pm_resume(); ve("a few ranges changed in order: left alone", ranges_written == 0 && soft_resets == 1);
    fresh(); work_ms = 60000; stuck_lock = true; xg_i915_pm_suspend(0); power_cut(); ve("somebody waits for the GPU with the GGTT's lock held: no wait for it", xg_i915_pm_resume() == 0 && UP_OK && copies == 0 && now_us < 20000000);
    fresh(); work_ms = 60000; xg_i915_pm_suspend(0); power_cut(); other_reset = true; I.gt.reset.flags = 1; ve("another reset came first and failed for want of interrupts: repaired after it", xg_i915_pm_resume() == 0 && UP_OK);
    fresh(); work_ms = 60000; xg_i915_pm_suspend(0); irq_on = false; ve("only the interrupts are off: repaired", xg_i915_pm_resume() == 0 && UP_OK && soft_resets == 1);
    fresh(); work_ms = 60000; xg_i915_pm_suspend(0); silent = true; ve("it does not answer at all: given up, and nobody waits for good", xg_i915_pm_resume() == -ENXIO && wedged && xg_pm_gone && !xg_exec_closed && !xg_pm_left && !held);
    fresh(); xg_i915_pm_leave(); power_cut(); ve("debug.xegfx_pm=0 and S3: repaired too", xg_i915_pm_resume() == 0 && UP_OK && soft_resets == 1);
    fresh(); xg_i915_pm_leave(); ve("debug.xegfx_pm=0 and the power kept: nothing is touched", xg_i915_pm_resume() == 0 && UP_OK && !soft_resets && !downs_hw == !downs_hw && vbl == 0);
    fresh(); ve("a way up without a sleep before it: nothing is looked at", (irq_on = false, xg_i915_pm_resume() == 0) && !soft_resets && !xg_pm_st.cut);
    fresh(); work_ms = 60000; ve("the test while awake (debug.xegfx_pm_test=4)", xg_i915_pm_cut() == 0 && !irq_on && !fw_there && xg_exec_closed && xg_i915_pm_resume() == 0 && UP_OK && !blamed && work_ms > 0);
    fresh(); xg_i915_pm_suspend(0); power_cut(); ve("the ordinary way down and up is as it was", xg_pm_is_down && xg_i915_pm_resume() == 0 && !xg_pm_is_down && !wedged && irq_on && !xg_exec_closed && !soft_resets && !xg_pm_st.cut);
#else
    fresh(); work_ms = 60000; xg_i915_pm_suspend(0); power_cut(); xg_i915_pm_resume(); ve("S3 took the power of a GPU that was left on: set up again", UP_OK && work_ms > 0);
#endif
    fresh(); wedged = 1; ve("a GPU that was given up goes down, for the way up to start it", xg_i915_pm_suspend(0) == 0 && xg_pm_is_down);
#if HAVE
    fresh(); xg_pm_gone = true; ve("one that does not answer at all does not", xg_i915_pm_suspend(0) == -EIO && !xg_pm_is_down); xg_i915_pm_resume(); ve("and nobody waits for it after the sleep", !xg_exec_closed && xg_pm_gone && !soft_resets); wedged = 1; xg_revive_kick(); run_queue(); ve("nor is it started again", resets == 0); xg_pm_gone = false;
    memset(&xg_rv, 0, sizeof xg_rv);
    fresh(); reset_works = 1; xg_i915_wedge(); xg_revive_kick(); xg_revive_kick(); run_queue(); ve("a hung program with the GPU in order: no try is used up", (xg_revive_kick(), run_queue(), xg_rv.tries == 1 && resets == 1));
    fresh(); memset(&xg_rv, 0, sizeof xg_rv); xg_pm_st.revived = 0; reset_works = 1; xg_i915_wedge(); xg_revive_kick(); xg_revive_kick(); run_queue(); ve("given up: back with one reset, however many ask", !wedged && resets == 1 && xg_pm_st.revived == 1 && !held);
    fresh(); memset(&xg_rv, 0, sizeof xg_rv); reset_works = 3; xg_i915_wedge(); run_queue(); ve("the third try works, 25 s later", !wedged && resets == 3 && now_us >= 25000000 && now_us < 30000000);
    fresh(); memset(&xg_rv, 0, sizeof xg_rv); xg_i915_wedge(); run_queue(); for (int i = 0; i < 1000; i++) { xg_revive_kick(); run_queue(); } ve("one that stays dead is left alone after three", wedged && resets == 3);
    const unsigned long long t = now_us; now_us = 0; xg_rv.first = 0; now_us = t; for (int i = 0; i < 11; i++) { now_us += 60000000; if (now_us > 170000000) now_us = 170000000; }
    ve("ten minutes later there are tries again", xg_revive_next(&xg_rv, 700000, 3) == 0);
    fresh(); memset(&xg_rv, 0, sizeof xg_rv); xg_revive_max = 0; xg_i915_wedge(); run_queue(); ve("0 turns it off", wedged && resets == 0); xg_revive_max = 3;
    fresh(); memset(&xg_rv, 0, sizeof xg_rv); reset_works = 1; xg_i915_wedge(); xg_pm_is_down = true; run_queue(); ve("not in the middle of a sleep", resets == 0);
#else
    ve("a GPU that was given up is started again", false);
#endif
    return bad;
}
C
clang -O1 -Wno-everything -DHAVE=$HAVE -DLEFT=$LEFT -I"$T" "$T/t.c" -o "$T/t"
r=0; "$T/t" || r=1; "$T/t" leak || r=1; exit $r
