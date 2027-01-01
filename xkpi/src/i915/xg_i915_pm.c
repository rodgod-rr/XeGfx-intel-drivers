// SPDX-License-Identifier: MIT
/*
 * The GPU down before a system sleep and up after it. macOS never told i915 about a sleep, so the driver woke up
 * believing the GPU was as it left it: after a sleep that cuts its power (S3) the firmware, the interrupts and the
 * page tables it had set up were gone and the first submission hung, and after a deep idle the desktop submitted while
 * the device was not back yet. This does what Linux's i915_drm_suspend(), _suspend_late(), _resume_early() and
 * _resume() do for the GT, with i915's own functions and in the same order; the display is XeGfxIntelFB's.
 *
 * Two differences. Linux stops userspace first; here WindowServer and the apps go on, so new submissions wait at one
 * gate (xg_exec_enter) and whoever wants the hardware awake waits at another (xg_rpm_get). And the GGTT is not cleared:
 * it also holds entries i915 knows nothing about (the firmware's console, the cursor, the frames on screen), so what is
 * in use is copied aside on the way down and written back only if the way up finds it changed.
 *
 * The rate control and RC6 stay on, as Linux leaves them for suspend-to-idle: they are what lets the package sleep, and
 * a sleep that cuts the power loses them anyway. The way up sets both again.
 */
#include <linux/delay.h>
#include <linux/pci.h>
#include <linux/wait.h>

#include "gem/i915_gem_pm.h"
#include "gt/intel_ggtt_fencing.h"
#include "gt/intel_gt.h"
#include "gt/intel_gt_pm.h"
#include "gt/intel_gt_requests.h"
#include "gt/intel_gtt.h"
#include "gt/intel_llc.h"
#include "gt/intel_rc6.h"
#include "gt/intel_reset.h"
#include "gt/intel_rps.h"
#include "gt/uc/abi/guc_errors_abi.h"
#include "gt/uc/intel_guc_reg.h"
#include "gt/uc/intel_uc.h"
#include "i915_drv.h"
#include "i915_irq.h"
#include "i915_reg.h"
#include "intel_clock_gating.h"
#include "intel_uncore.h"
#include "intel_wakeref.h"

#include "xg_i915.h"
#include "xg_pm.h"
#include "xg_revive.h"
#include "xg_vblank.h"

#define XG_RPM_DOWN	(-(1 << 30))	/* added to the users while the GPU is down */
#define XG_IDLE_WAIT	(5 * HZ)

static DECLARE_WAIT_QUEUE_HEAD(xg_pm_wq);
static DEFINE_MUTEX(xg_pm_lock);	/* one way down or up at a time */
static atomic_t xg_rpm_users = ATOMIC_INIT(0);
static atomic_t xg_exec_in = ATOMIC_INIT(0);
static int xg_exec_closed;
static struct task_struct *xg_pm_owner;	/* the thread taking the GPU down or up passes both gates */
static bool xg_pm_is_down;
static bool xg_pm_gone;	/* the registers did not answer after a sleep: nothing here can bring it back */
static bool xg_pm_left;	/* the Mac went to sleep with the GPU on: the way up looks whether it still is */

struct xg_pte_save {
	u64 start;	/* first page of the range */
	u64 n;
};
static struct xg_pte_save *xg_pte_range;
static u64 *xg_pte;
static unsigned int xg_pte_ranges;
static u64 xg_pte_pages;

static struct {
	unsigned int downs, ups, refused, lost, wedged, revived, unrevived, cut, uncut;
	int err;
	unsigned int down_ms, up_ms, alive_ms, ranges, changed;
	unsigned long long pages;
} xg_pm_st;

/* --- the gates --- */

bool
xg_rpm_try_get(void)
{
	int v = atomic_read(&xg_rpm_users);

	do {
		if (unlikely(v < 0) && READ_ONCE(xg_pm_owner) != current)
			return (false);
	} while (!atomic_try_cmpxchg(&xg_rpm_users, &v, v + 1));
	return (true);
}

void
xg_rpm_get(void)
{
	while (unlikely(!xg_rpm_try_get()))
		wait_event(xg_pm_wq, atomic_read(&xg_rpm_users) >= 0);
}

void
xg_rpm_get_held(void)
{
	atomic_inc(&xg_rpm_users);
}

void
xg_rpm_put(void)
{
	atomic_dec(&xg_rpm_users);
}

int
xg_exec_enter(void)
{
	int err;

	for (;;) {
		atomic_inc(&xg_exec_in);
		smp_mb__after_atomic();
		if (likely(!READ_ONCE(xg_exec_closed)))
			return (0);
		atomic_dec(&xg_exec_in);
		err = wait_event_killable(xg_pm_wq, !READ_ONCE(xg_exec_closed));
		if (err)
			return (err);
	}
}

void
xg_exec_leave(void)
{
	atomic_dec(&xg_exec_in);
}

static void
xg_rpm_open(void)
{
	WRITE_ONCE(xg_pm_owner, NULL);
	if (atomic_read(&xg_rpm_users) < 0)
		atomic_sub(XG_RPM_DOWN, &xg_rpm_users);
	smp_mb();
	wake_up_all(&xg_pm_wq);
}

static void
xg_gates_open(void)
{
	WRITE_ONCE(xg_exec_closed, 0);
	xg_rpm_open();
}

/* --- the GGTT entries in use --- */

static u64 __iomem *
xg_gsm(struct i915_ggtt *ggtt)
{
	return ((u64 __iomem *)ggtt->gsm);
}

static void
xg_ggtt_forget(void)
{
	kvfree(xg_pte_range);
	kvfree(xg_pte);
	xg_pte_range = NULL;
	xg_pte = NULL;
	xg_pte_ranges = 0;
	xg_pte_pages = 0;
}

/* a GPU that does not finish may have somebody waiting for it with this lock held: not for good */
static bool
xg_ggtt_try(struct i915_ggtt *ggtt)
{
	unsigned int i;

	for (i = 0; i < 50; i++) {
		if (mutex_trylock(&ggtt->vm.mutex))
			return (true);
		usleep_range(2000, 3000);
	}
	return (false);
}

/* every range somebody has reserved: i915's own, the console, the frames on screen, and the top (firmware, cursor).
 * quiet: the GPU has nothing left to do, so nobody holds the lock for long */
static int
xg_ggtt_save(struct i915_ggtt *ggtt, bool quiet)
{
	struct drm_mm_node *node;
	unsigned int r = 0, ranges = 0;
	u64 pages = 0, at = 0, i;
	int err = 0;

	xg_ggtt_forget();
	if (quiet)
		mutex_lock(&ggtt->vm.mutex);
	else if (!xg_ggtt_try(ggtt))
		return (-EBUSY);
	drm_mm_for_each_node(node, &ggtt->vm.mm) {
		ranges++;
		pages += node->size / I915_GTT_PAGE_SIZE;
	}
	mutex_unlock(&ggtt->vm.mutex);
	if (!ranges)
		return (0);
	xg_pte_range = kvmalloc_array(ranges, sizeof(*xg_pte_range), GFP_KERNEL);
	xg_pte = kvmalloc_array(pages, sizeof(*xg_pte), GFP_KERNEL);
	if (!xg_pte_range || !xg_pte) {
		xg_ggtt_forget();
		return (-ENOMEM);
	}
	/* a range is only added or taken with a runtime reference, and there is none now but ours */
	if (quiet)
		mutex_lock(&ggtt->vm.mutex);
	else if (!xg_ggtt_try(ggtt)) {
		xg_ggtt_forget();
		return (-EBUSY);
	}
	drm_mm_for_each_node(node, &ggtt->vm.mm) {
		const u64 n = node->size / I915_GTT_PAGE_SIZE;

		if (r == ranges || at + n > pages) {
			err = -EAGAIN;
			break;
		}
		xg_pte_range[r].start = node->start / I915_GTT_PAGE_SIZE;
		xg_pte_range[r++].n = n;
		for (i = 0; i < n; i++)
			xg_pte[at++] = readq(&xg_gsm(ggtt)[node->start / I915_GTT_PAGE_SIZE + i]);
	}
	mutex_unlock(&ggtt->vm.mutex);
	if (err) {
		xg_ggtt_forget();
		return (err);
	}
	xg_pte_ranges = r;
	xg_pte_pages = at;
	return (0);
}

/* the number of ranges that had changed, written back or only counted. The caller holds the lock */
static unsigned int
xg_ggtt_walk(struct i915_ggtt *ggtt, bool write)
{
	unsigned int r, changed = 0;
	u64 at = 0, i;

	for (r = 0; r < xg_pte_ranges; at += xg_pte_range[r].n, r++) {
		u64 __iomem *p = xg_gsm(ggtt) + xg_pte_range[r].start;
		const u64 n = xg_pte_range[r].n;

		if (!n || (readq(&p[0]) == xg_pte[at] && readq(&p[n / 2]) == xg_pte[at + n / 2] &&
		    readq(&p[n - 1]) == xg_pte[at + n - 1]))
			continue;
		changed++;
		if (!write)
			continue;
		for (i = 0; i < n; i++)
			writeq(xg_pte[at + i], &p[i]);
		(void)readq(&p[n - 1]);
	}
	return (changed);
}

/* the number of ranges that had changed; 0 leaves every entry alone */
static unsigned int
xg_ggtt_restore(struct i915_ggtt *ggtt)
{
	unsigned int changed;

	mutex_lock(&ggtt->vm.mutex);
	changed = xg_ggtt_walk(ggtt, true);
	mutex_unlock(&ggtt->vm.mutex);
	return (changed);
}

/* --- down --- */

static struct drm_i915_private *
xg_pm_i915(struct pci_dev **pdevp)
{
	struct pci_dev *pdev = NULL;

	while ((pdev = lkpi_pci_get_device(PCI_VENDOR_ID_INTEL, PCI_ANY_ID, pdev)) != NULL)
		if (pdev_to_i915(pdev) != NULL) {
			*pdevp = pdev;
			return (pdev_to_i915(pdev));
		}
	return (NULL);
}

static int
xg_pm_quiet(struct drm_i915_private *i915)
{
	unsigned long end = jiffies + XG_IDLE_WAIT;
	struct intel_gt *gt;
	unsigned int id;

	WRITE_ONCE(xg_exec_closed, 1);
	smp_mb();
	while (atomic_read(&xg_exec_in) != 0) {
		if (time_after(jiffies, end))
			return (-EBUSY);
		usleep_range(500, 1000);
	}
	/* i915_gem_suspend() gives up on the GPU after half a second and cancels everybody's work: wait longer here, and
	 * leave the GPU running if something still will not finish. Most laptops keep its power, and then nobody loses
	 * anything; the way up looks whether this one did (xg_pm_after_left) */
	for_each_gt(gt, i915, id)
		if (intel_gt_wait_for_idle(gt, XG_IDLE_WAIT))
			return (-ETIME);
	return (0);
}

/* i915_gem_suspend(), with a limit. Its last step waits for the engines to park for as long as it takes
 * (intel_gt_pm_wait_for_idle), and a reference that never goes away, as one lost with a reset, then held the sleep until
 * macOS panicked after 180 s (issue 44). Here such a GPU stays up instead. */
static int
xg_pm_park(struct drm_i915_private *i915)
{
	struct intel_gt *gt;
	unsigned long end;
	unsigned int id;

	intel_wakeref_auto(&i915->runtime_pm.userfault_wakeref, 0);
	rcu_barrier();
	flush_workqueue(i915->wq);
	for_each_gt(gt, i915, id)
		intel_gt_bind_context_set_unready(gt);
	for_each_gt(gt, i915, id) {
		end = jiffies + XG_IDLE_WAIT;
		while (intel_gt_pm_is_awake(gt)) {
			if (time_after(jiffies, end)) {
				printf("xegfx: sleep: GT%u does not park, somebody still holds it awake\n", id);
				return (-ETIME);
			}
			intel_gt_retire_requests(gt);
			usleep_range(500, 1000);
		}
		intel_wakeref_unlock_wait(&gt->wakeref);	/* the park itself, on its worker */
	}
	i915_gem_drain_freed_objects(i915);
	return (0);
}

int
xg_i915_pm_suspend(int reset)
{
	struct drm_i915_private *i915;
	struct pci_dev *pdev;
	struct intel_gt *gt;
	unsigned int id, i;
	ktime_t t0 = ktime_get();
	int err;

	if ((i915 = xg_pm_i915(&pdev)) == NULL)
		return (-ENODEV);
	mutex_lock(&xg_pm_lock);
	if (xg_pm_is_down) {
		err = 0;
		goto out;
	}
	err = -EBUSY;
	for_each_gt(gt, i915, id)
		if (atomic_read(&gt->user_wakeref))
			goto refuse;	/* xegfx.gtawake holds the GPU awake for good */
	/* one that i915 gave up on goes down like any other: the way up starts it again (gt_sanitize), as in Linux */
	if (xg_pm_gone) {
		err = -EIO;
		goto refuse;
	}
	if ((err = xg_pm_quiet(i915)) != 0)
		goto refuse;
	if ((err = xg_pm_park(i915)) != 0) {
		for_each_gt(gt, i915, id)
			intel_gt_bind_context_set_ready(gt);
		goto refuse;
	}

	/* the last references go with the park of the engines, from a worker */
	err = -EBUSY;
	for (i = 0; i < 500; i++) {
		if (atomic_cmpxchg(&xg_rpm_users, 0, XG_RPM_DOWN) == 0) {
			err = 0;
			break;
		}
		usleep_range(1000, 2000);
	}
	if (err) {
		printf("xegfx: sleep: %d runtime references left\n", atomic_read(&xg_rpm_users));
		for_each_gt(gt, i915, id)
			intel_gt_bind_context_set_ready(gt);
		goto refuse;
	}
	WRITE_ONCE(xg_pm_owner, current);
	if ((err = xg_ggtt_save(to_gt(i915)->ggtt, true)) != 0) {
		for_each_gt(gt, i915, id)
			intel_gt_bind_context_set_ready(gt);
		goto refuse;
	}
	for_each_gt(gt, i915, id)
		intel_uc_suspend(&gt->uc);
	if (reset)
		for_each_gt(gt, i915, id)
			if (intel_gt_reset_all_engines(gt))
				printf("xegfx: sleep: the test's reset of GT%u failed\n", id);
	intel_irq_suspend(i915);
	for_each_gt(gt, i915, id)
		intel_uncore_suspend(gt->uncore);
	WRITE_ONCE(xg_pm_owner, NULL);
	xg_pm_is_down = true;
	xg_pm_left = false;
	xg_pm_st.downs++;
	xg_pm_st.ranges = xg_pte_ranges;
	xg_pm_st.pages = xg_pte_pages;
	xg_pm_st.down_ms = (unsigned int)ktime_ms_delta(ktime_get(), t0);
	goto out;
refuse:
	/* what holds it may still end, so its references pass; new submissions wait for the way up, which every caller asks
	 * for: the power may go now (S3), and then nothing sent before the GPU is set up again would be answered */
	WRITE_ONCE(xg_exec_closed, 1);
	xg_rpm_open();
	xg_pm_left = true;
	(void)xg_ggtt_save(to_gt(i915)->ggtt, false);
	xg_pm_st.refused++;
	printf("xegfx: sleep: the GPU stays up (%d)\n", err);
out:
	xg_pm_st.err = err;
	mutex_unlock(&xg_pm_lock);
	pci_dev_put(pdev);
	return (err);
}

/* --- up --- */

/* the registers read as all ones until the device answers again */
static bool
xg_pm_alive(struct drm_i915_private *i915)
{
	void __iomem *regs = intel_uncore_regs(&i915->uncore);
	ktime_t t0 = ktime_get();
	unsigned int i;

	for (i = 0; i < 1500; i++) {
		if (raw_reg_read(regs, GEN11_GFX_MSTR_IRQ) != ~0u) {
			xg_pm_st.alive_ms = (unsigned int)ktime_ms_delta(ktime_get(), t0);
			return (true);
		}
		usleep_range(2000, 3000);
	}
	return (false);
}

/* the Mac goes to sleep and nobody takes the GPU down (debug.xegfx_pm=0): the way up still looks after it */
void
xg_i915_pm_leave(void)
{
	mutex_lock(&xg_pm_lock);
	xg_pm_left = true;
	mutex_unlock(&xg_pm_lock);
}

/* let everybody go on to an error instead of waiting for good */
static void
xg_pm_lose(struct drm_i915_private *i915)
{
	struct intel_gt *gt;
	unsigned int id;

	printf("xegfx: sleep: the GPU does not answer after the sleep\n");
	for_each_gt(gt, i915, id)
		set_bit(I915_WEDGED, &gt->reset.flags);
	xg_pm_gone = true;
	xg_pm_st.lost++;
}

/* Did the GPU lose its power with i915 believing it up? Its firmware is gone then, and interrupts are off. Both are looked
 * at more than once, as the interrupt handler turns them off for a moment. The caller keeps resets away, which load the
 * firmware again; one that failed before the caller came counts as well */
static bool
xg_pm_was_cut(struct drm_i915_private *i915)
{
	void __iomem *regs = intel_uncore_regs(&i915->uncore);
	bool irqs = GRAPHICS_VER_FULL(i915) >= IP_VER(12, 10);	/* those have another register for it */
	bool fw = true;
	struct intel_gt *gt;
	unsigned int id, i;

	for (i = 0; i < 20 && !irqs; i++) {
		irqs = (raw_reg_read(regs, GEN11_GFX_MSTR_IRQ) & GEN11_MASTER_IRQ) != 0;
		if (!irqs)
			usleep_range(200, 400);
	}
	for_each_gt(gt, i915, id) {
		bool ready = !intel_uc_uses_guc_submission(&gt->uc);

		for (i = 0; i < 5 && !ready; i++) {
			ready = REG_FIELD_GET(GS_UKERNEL_MASK, intel_uncore_read(gt->uncore, GUC_STATUS)) ==
			    INTEL_GUC_LOAD_STATUS_READY;
			if (!ready)
				usleep_range(1000, 2000);
		}
		fw = fw && ready && !intel_gt_is_wedged(gt);
	}
	if (irqs && fw)
		return (false);
	printf("xegfx: sleep: the GPU was left on and lost its power (interrupts %s, firmware %s): it is set up again\n",
	    irqs ? "on" : "off", fw ? "there" : "gone");
	return (true);
}

/*
 * The way up of a GPU that was left on. S3 cuts its power all the same, and i915's own reset does not repair that: it loads
 * the firmware but leaves the interrupts off, so no answer is ever seen and every try to start it again fails (issue 64).
 * This sets up what a reset takes for granted, as the ordinary way up does, and then resets it as intel_gt_handle_error()
 * does but with nobody to blame: what was running starts again instead of ending in an error.
 */
static int
xg_pm_after_left(struct drm_i915_private *i915, struct pci_dev *pdev)
{
	struct i915_ggtt *ggtt = to_gt(i915)->ggtt;
	struct intel_gt *gt;
	intel_wakeref_t wf = intel_runtime_pm_get(&i915->runtime_pm);
	unsigned int id;
	ktime_t t0 = ktime_get();
	bool cut;
	int err = 0;

	for_each_gt(gt, i915, id)
		while (test_and_set_bit(I915_RESET_BACKOFF, &gt->reset.flags))
			wait_event(gt->reset.queue, !test_bit(I915_RESET_BACKOFF, &gt->reset.flags));
	cut = xg_pm_was_cut(i915);
	if (!cut)
		goto done;
	xg_pm_st.cut++;
	synchronize_rcu_expedited();
	pci_set_master(pdev);
	for_each_gt(gt, i915, id) {
		synchronize_srcu_expedited(&gt->reset.backoff_srcu);
		intel_uncore_suspend(gt->uncore);	/* who holds it awake is kept, and gets it back in the next line */
		intel_gt_resume_early(gt);
	}
	/* the copy is of a GPU at work, so a few ranges may have changed in order: only a table that is gone is written */
	xg_pm_st.changed = 0;
	if (xg_pte_ranges && xg_ggtt_try(ggtt)) {
		if (xg_ggtt_walk(ggtt, false) * 2 > xg_pte_ranges)
			xg_pm_st.changed = xg_ggtt_walk(ggtt, true);
		mutex_unlock(&ggtt->vm.mutex);
	}
	for_each_gt(gt, i915, id)
		setup_private_pat(gt);
	ggtt->invalidate(ggtt);
	intel_irq_suspend(i915);
	intel_irq_resume(i915);
	xg_vblank_resume();
	intel_clock_gating_init(i915);
	for_each_gt(gt, i915, id) {
		intel_gt_reset(gt, 0, "power lost in a sleep");
		if (intel_gt_is_wedged(gt)) {
			err = -EIO;
			continue;
		}
		/* a reset keeps these, a power cut does not */
		intel_uncore_forcewake_get(gt->uncore, FORCEWAKE_ALL);
		intel_rc6_sanitize(&gt->rc6);
		intel_rps_enable(&gt->rps);
		intel_llc_enable(&gt->llc);
		intel_rc6_enable(&gt->rc6);
		intel_uncore_forcewake_put(gt->uncore, FORCEWAKE_ALL);
	}
	if (err)
		xg_pm_st.uncut++;
	printf("xegfx: sleep: the GPU that was left on is set up again in %u ms, %u of %u GGTT ranges written back, result %d\n",
	    (unsigned int)ktime_ms_delta(ktime_get(), t0), xg_pm_st.changed, xg_pte_ranges, err);
done:
	for_each_gt(gt, i915, id) {
		clear_bit_unlock(I915_RESET_BACKOFF, &gt->reset.flags);
		smp_mb__after_atomic();
		wake_up_all(&gt->reset.queue);
	}
	intel_runtime_pm_put(&i915->runtime_pm, wf);
	return (err);
}

int
xg_i915_pm_resume(void)
{
	struct drm_i915_private *i915;
	struct i915_ggtt *ggtt;
	struct pci_dev *pdev;
	struct intel_gt *gt;
	unsigned int id;
	ktime_t t0 = ktime_get();
	int err = 0;

	if ((i915 = xg_pm_i915(&pdev)) == NULL)
		return (-ENODEV);
	mutex_lock(&xg_pm_lock);
	if (!xg_pm_is_down) {
		if (!xg_pm_left)
			goto out;
		if (!xg_pm_gone) {
			if (xg_pm_alive(i915)) {
				err = xg_pm_after_left(i915, pdev);
			} else {
				xg_pm_lose(i915);
				err = -ENXIO;
			}
			if (err)
				xg_pm_st.err = err;
		}
		xg_pm_left = false;
		xg_ggtt_forget();
		xg_gates_open();
		if (err == -EIO)
			xg_revive_kick();
		goto out;
	}
	WRITE_ONCE(xg_pm_owner, current);
	ggtt = to_gt(i915)->ggtt;
	if (!xg_pm_alive(i915)) {
		xg_pm_lose(i915);
		err = -ENXIO;
		goto up;
	}
	pci_set_master(pdev);
	for_each_gt(gt, i915, id)
		intel_gt_resume_early(gt);
	xg_pm_st.changed = xg_ggtt_restore(ggtt);
	for_each_gt(gt, i915, id)
		setup_private_pat(gt);
	ggtt->invalidate(ggtt);
	intel_ggtt_restore_fences(ggtt);
	/* before the first request, as Linux says: without interrupts it would hang */
	intel_irq_resume(i915);
	xg_vblank_resume();
	i915_gem_resume(i915);
	intel_clock_gating_init(i915);
	for_each_gt(gt, i915, id)
		if (intel_gt_is_wedged(gt)) {
			xg_pm_st.wedged++;
			err = -EIO;
		}
	xg_pm_st.ups++;
up:
	xg_ggtt_forget();
	xg_pm_is_down = false;
	xg_gates_open();
	xg_pm_st.err = err;
	xg_pm_st.up_ms = (unsigned int)ktime_ms_delta(ktime_get(), t0);
	printf("xegfx: sleep: GPU down in %u ms, up in %u ms (answered after %u), %u of %u GGTT ranges written back, result %d\n",
	    xg_pm_st.down_ms, xg_pm_st.up_ms, xg_pm_st.alive_ms, xg_pm_st.changed, xg_pm_st.ranges, err);
	if (err == -EIO)
		xg_revive_kick();
out:
	mutex_unlock(&xg_pm_lock);
	pci_dev_put(pdev);
	return (err);
}

/* --- a GPU that i915 gave up on --- */

/* When a full reset fails, i915 marks the GPU as wedged, and from then on every submission and every new context gets -EIO.
 * WindowServer dies of it, and the next one finds no Metal device ("Failed to create MetalDevice"), so the screen stays black
 * until a restart. i915's next full reset would clear the mark and start the firmware again, but nothing asks for one: this
 * does, when somebody is refused. */
int xg_revive_max = 3;		/* debug.xegfx_revive, xegfxrevive=N: tries in ten minutes, 0 = never */
static struct xg_revive xg_rv;
static struct delayed_work xg_rv_work;
static DEFINE_MUTEX(xg_rv_lock);
static bool xg_rv_ready;
static atomic_t xg_rv_pending = ATOMIC_INIT(0);

static void
xg_revive_worker(struct work_struct *work)
{
	struct drm_i915_private *i915;
	struct pci_dev *pdev;
	struct intel_gt *gt;
	unsigned int id;
	bool tried = false, dead = false;

	if ((i915 = xg_pm_i915(&pdev)) == NULL) {
		atomic_set(&xg_rv_pending, 0);
		return;
	}
	mutex_lock(&xg_pm_lock);	/* not in the middle of a sleep, which does it by itself */
	if (!xg_pm_is_down && !xg_pm_gone)
		for_each_gt(gt, i915, id)
			if (intel_gt_is_wedged(gt)) {
				tried = true;
				intel_gt_handle_error(gt, ALL_ENGINES, 0, "another try at a GPU that was given up");
				if (intel_gt_is_wedged(gt))
					dead = true;
			}
	if (dead)
		xg_pm_st.unrevived++;
	else if (tried)
		xg_pm_st.revived++;
	mutex_unlock(&xg_pm_lock);
	pci_dev_put(pdev);
	if (tried)
		printf("xegfx: the GPU had been given up: %s\n", dead ? "it did not start again" : "it runs again");
	atomic_set(&xg_rv_pending, 0);
	if (dead)
		xg_revive_kick();
}

/* a program that hung gets -EIO too, with the GPU in order: only one that is given up counts as a try */
static bool
xg_revive_needed(void)
{
	struct drm_i915_private *i915;
	struct pci_dev *pdev;
	struct intel_gt *gt;
	unsigned int id;
	bool yes = false;

	if ((i915 = xg_pm_i915(&pdev)) == NULL)
		return (false);
	for_each_gt(gt, i915, id)
		if (intel_gt_is_wedged(gt))
			yes = true;
	pci_dev_put(pdev);
	return (yes);
}

void
xg_revive_kick(void)
{
	const int max = READ_ONCE(xg_revive_max);
	long ms;

	if (max <= 0 || atomic_read(&xg_rv_pending) != 0 || READ_ONCE(xg_pm_gone) || !xg_revive_needed() ||
	    atomic_cmpxchg(&xg_rv_pending, 0, 1) != 0)
		return;
	mutex_lock(&xg_rv_lock);
	if (!xg_rv_ready) {
		INIT_DELAYED_WORK(&xg_rv_work, xg_revive_worker);
		xg_rv_ready = true;
	}
	ms = xg_revive_next(&xg_rv, ktime_to_ms(ktime_get()), (unsigned int)max);
	mutex_unlock(&xg_rv_lock);
	if (ms < 0)
		atomic_set(&xg_rv_pending, 0);
	else
		queue_delayed_work(system_unbound_wq, &xg_rv_work, msecs_to_jiffies((unsigned int)ms));
}

/* for a test: give the GPU up on purpose, as after a failed reset. Whoever draws at that moment loses its device */
int
xg_i915_wedge(void)
{
	struct drm_i915_private *i915;
	struct pci_dev *pdev;
	struct intel_gt *gt;
	unsigned int id;

	if ((i915 = xg_pm_i915(&pdev)) == NULL)
		return (-ENODEV);
	for_each_gt(gt, i915, id)
		intel_gt_set_wedged(gt);
	pci_dev_put(pdev);
	xg_revive_kick();
	return (0);
}

/* for a test while awake: what S3 does to a GPU that was left on. The work in it stays; xg_i915_pm_resume() follows */
int
xg_i915_pm_cut(void)
{
	struct drm_i915_private *i915;
	struct pci_dev *pdev;
	struct intel_gt *gt;
	intel_wakeref_t wf;
	unsigned int id;
	int err = 0;

	if ((i915 = xg_pm_i915(&pdev)) == NULL)
		return (-ENODEV);
	mutex_lock(&xg_pm_lock);
	if (xg_pm_is_down || xg_pm_gone) {
		err = -EBUSY;
		goto out;
	}
	WRITE_ONCE(xg_exec_closed, 1);
	xg_pm_left = true;
	(void)xg_ggtt_save(to_gt(i915)->ggtt, false);
	intel_irq_suspend(i915);
	wf = intel_runtime_pm_get(&i915->runtime_pm);
	for_each_gt(gt, i915, id)
		if (intel_gt_reset_all_engines(gt) || intel_reset_guc(gt))
			err = -EIO;
	intel_runtime_pm_put(&i915->runtime_pm, wf);
out:
	mutex_unlock(&xg_pm_lock);
	pci_dev_put(pdev);
	return (err);
}

int
xg_i915_pm_down(void)
{
	return (READ_ONCE(xg_pm_is_down) ? 1 : 0);
}

static struct drm_i915_private *xg_peek_gpu;	/* never detached again, so the recorder may keep it */

void
xg_i915_peek_init(void)
{
	struct pci_dev *pdev;
	struct drm_i915_private *i915 = xg_pm_i915(&pdev);

	if (i915 == NULL)
		return;
	WRITE_ONCE(xg_peek_gpu, i915);
	pci_dev_put(pdev);
}

void
xg_i915_peek(struct xg_i915_peek *p)
{
	struct drm_i915_private *i915 = READ_ONCE(xg_peek_gpu);
	struct intel_gt *gt;

	memset(p, 0, sizeof(*p));
	if (i915 == NULL)
		return;
	gt = to_gt(i915);
	p->users = atomic_read(&xg_rpm_users);
	p->exec = atomic_read(&xg_exec_in);
	p->g2h = atomic_read(&gt->uc.guc.outstanding_submission_g2h);
	p->down = READ_ONCE(xg_pm_is_down);
	p->resets = i915_reset_count(&i915->gpu_error);
	p->awake = intel_gt_pm_is_awake(gt);
	/* needs no forcewake (gen12's __read_cagf); all ones when the power went between the check and the read */
	if (p->awake && !p->down && p->users >= 0) {
		p->mhz = intel_rps_read_actual_frequency_fw(&gt->rps);
		if (p->mhz > 5000)
			p->mhz = 0;
	}
}

int
xg_i915_pm_info(char *buf, unsigned long len)
{
	return (snprintf(buf, len, "%s | downs %u ups %u refused %u lost %u wedged %u last %d | down %u ms up %u ms answered %u ms | "
	    "ggtt ranges %u pages %llu written back %u | users %d in exec %d | given up: back %u not back %u | power lost while on %u not back %u",
	    READ_ONCE(xg_pm_is_down) ? "down" : "up", xg_pm_st.downs, xg_pm_st.ups, xg_pm_st.refused, xg_pm_st.lost, xg_pm_st.wedged,
	    xg_pm_st.err, xg_pm_st.down_ms, xg_pm_st.up_ms, xg_pm_st.alive_ms, xg_pm_st.ranges, xg_pm_st.pages, xg_pm_st.changed,
	    atomic_read(&xg_rpm_users), atomic_read(&xg_exec_in), xg_pm_st.revived, xg_pm_st.unrevived, xg_pm_st.cut, xg_pm_st.uncut));
}
