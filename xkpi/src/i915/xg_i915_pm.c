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
#include "gt/intel_reset.h"
#include "gt/uc/intel_uc.h"
#include "i915_drv.h"
#include "i915_irq.h"
#include "i915_reg.h"
#include "intel_clock_gating.h"
#include "intel_uncore.h"

#include "xg_i915.h"
#include "xg_pm.h"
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

struct xg_pte_save {
	u64 start;	/* first page of the range */
	u64 n;
};
static struct xg_pte_save *xg_pte_range;
static u64 *xg_pte;
static unsigned int xg_pte_ranges;
static u64 xg_pte_pages;

static struct {
	unsigned int downs, ups, refused, lost, wedged;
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
xg_gates_open(void)
{
	WRITE_ONCE(xg_pm_owner, NULL);
	if (atomic_read(&xg_rpm_users) < 0)
		atomic_sub(XG_RPM_DOWN, &xg_rpm_users);
	WRITE_ONCE(xg_exec_closed, 0);
	smp_mb();
	wake_up_all(&xg_pm_wq);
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

/* every range somebody has reserved: i915's own, the console, the frames on screen, and the top (firmware, cursor) */
static int
xg_ggtt_save(struct i915_ggtt *ggtt)
{
	struct drm_mm_node *node;
	unsigned int r = 0, ranges = 0;
	u64 pages = 0, at = 0, i;
	int err = 0;

	xg_ggtt_forget();
	mutex_lock(&ggtt->vm.mutex);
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
	mutex_lock(&ggtt->vm.mutex);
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

/* the number of ranges that had changed; 0 leaves every entry alone */
static unsigned int
xg_ggtt_restore(struct i915_ggtt *ggtt)
{
	unsigned int r, changed = 0;
	u64 at = 0, i;

	mutex_lock(&ggtt->vm.mutex);
	for (r = 0; r < xg_pte_ranges; at += xg_pte_range[r].n, r++) {
		u64 __iomem *p = xg_gsm(ggtt) + xg_pte_range[r].start;
		const u64 n = xg_pte_range[r].n;

		if (!n || (readq(&p[0]) == xg_pte[at] && readq(&p[n / 2]) == xg_pte[at + n / 2] &&
		    readq(&p[n - 1]) == xg_pte[at + n - 1]))
			continue;
		for (i = 0; i < n; i++)
			writeq(xg_pte[at + i], &p[i]);
		(void)readq(&p[n - 1]);
		changed++;
	}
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
	 * leave the GPU running, as it was before this file existed, if something still will not finish */
	for_each_gt(gt, i915, id)
		if (intel_gt_wait_for_idle(gt, XG_IDLE_WAIT))
			return (-ETIME);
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
	for_each_gt(gt, i915, id)
		if (intel_gt_is_wedged(gt)) {
			err = -EIO;	/* nothing left to save; the way up would hide a dead GPU */
			goto refuse;
		}
	if ((err = xg_pm_quiet(i915)) != 0)
		goto refuse;
	i915_gem_suspend(i915);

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
	if ((err = xg_ggtt_save(to_gt(i915)->ggtt)) != 0) {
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
	xg_pm_st.downs++;
	xg_pm_st.ranges = xg_pte_ranges;
	xg_pm_st.pages = xg_pte_pages;
	xg_pm_st.down_ms = (unsigned int)ktime_ms_delta(ktime_get(), t0);
	goto out;
refuse:
	xg_gates_open();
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
	if (!xg_pm_is_down)
		goto out;
	WRITE_ONCE(xg_pm_owner, current);
	ggtt = to_gt(i915)->ggtt;
	if (!xg_pm_alive(i915)) {
		/* let everybody go on to an error instead of waiting for good */
		printf("xegfx: sleep: the GPU does not answer after the sleep\n");
		for_each_gt(gt, i915, id)
			set_bit(I915_WEDGED, &gt->reset.flags);
		xg_pm_st.lost++;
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

int
xg_i915_pm_info(char *buf, unsigned long len)
{
	return (snprintf(buf, len, "%s | downs %u ups %u refused %u lost %u wedged %u last %d | down %u ms up %u ms answered %u ms | "
	    "ggtt ranges %u pages %llu written back %u | users %d in exec %d",
	    READ_ONCE(xg_pm_is_down) ? "down" : "up", xg_pm_st.downs, xg_pm_st.ups, xg_pm_st.refused, xg_pm_st.lost, xg_pm_st.wedged,
	    xg_pm_st.err, xg_pm_st.down_ms, xg_pm_st.up_ms, xg_pm_st.alive_ms, xg_pm_st.ranges, xg_pm_st.pages, xg_pm_st.changed,
	    atomic_read(&xg_rpm_users), atomic_read(&xg_exec_in)));
}
