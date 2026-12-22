// SPDX-License-Identifier: MIT
/*
 * XeGfx stages 4 and 5: after i915 attaches, report whether its GTs are usable (probe returns 0 even when GuC
 * loading failed and the GT was wedged), then run one kernel-context request on every uabi engine (stage 5), then
 * have every engine write a dword the CPU can read back (stage 6).
 * <wtl> project: xegfx | author: watchthelight </wtl>
 */
#include <linux/pci.h>
#include <linux/string.h>

#include "i915_drv.h"
#include "i915_request.h"
#include "gt/intel_engine.h"
#include "gt/intel_engine_pm.h"
#include "gt/intel_gt_pm.h"
#include "gt/intel_gpu_commands.h"
#include "gt/intel_ring.h"
#include "gt/intel_gt.h"
#include "gt/uc/intel_uc.h"
#include "gt/intel_gtt.h"
#include "i915_gem_gtt.h"

#include "xg_i915.h"

static struct drm_i915_private *
xg_i915_find(struct pci_dev **pdevp)
{
	struct pci_dev *pdev = NULL;

	while ((pdev = lkpi_pci_get_device(PCI_VENDOR_ID_INTEL, PCI_ANY_ID, pdev)) != NULL)
		if (pdev_to_i915(pdev) != NULL) {
			*pdevp = pdev;
			return (pdev_to_i915(pdev));
		}
	return (NULL);
}

int
xg_i915_state(struct xg_i915_state *st)
{
	struct drm_i915_private *i915;
	struct intel_engine_cs *engine;
	struct intel_uc_fw_ver *v;
	struct pci_dev *pdev;
	struct intel_gt *gt;
	unsigned int id;

	memset(st, 0, sizeof(*st));
	st->render_minor = -1;
	if ((i915 = xg_i915_find(&pdev)) == NULL)
		return (-ENODEV);
	for_each_gt(gt, i915, id) {
		st->gts++;
		if (intel_gt_is_wedged(gt))
			st->wedged |= 1 << id;
	}
	gt = to_gt(i915);
	st->guc_status = __intel_uc_fw_status(&gt->uc.guc.fw);
	st->huc_status = __intel_uc_fw_status(&gt->uc.huc.fw);
	st->gsc_status = __intel_uc_fw_status(&gt->uc.gsc.fw);
	st->guc_submission = intel_uc_uses_guc_submission(&gt->uc);
	v = &gt->uc.guc.fw.file_selected.ver;
	st->guc_ver = v->major << 16 | (v->minor & 0xff) << 8 | (v->patch & 0xff);
	for_each_uabi_engine(engine, i915)
		st->engines++;
	if (i915->drm.render != NULL)
		st->render_minor = i915->drm.render->index;
	pci_dev_put(pdev);
	return (0);
}

int
xg_i915_gtawake(int level)
{
	struct drm_i915_private *i915;
	struct pci_dev *pdev;
	struct intel_gt *gt;
	unsigned int id;
	int n = 0;

	if (level <= 0)
		return (0);
	if ((i915 = xg_i915_find(&pdev)) == NULL)
		return (-ENODEV);
	/* what i915's forcewake_user debugfs file does on open; never released, the A/B runs to the next restart */
	for_each_gt(gt, i915, id) {
		atomic_inc(&gt->user_wakeref);
		intel_gt_pm_get_untracked(gt);
		if (level >= 2)
			intel_uncore_forcewake_user_get(gt->uncore);
		n++;
	}
	pci_dev_put(pdev);
	printf("xegfx: gtawake %d held on %d GTs\n", level, n);
	return (n);
}

int
xg_i915_exec(struct xg_i915_exec *ex, int timeout_ms)
{
	struct drm_i915_private *i915;
	struct intel_engine_cs *engine;
	struct i915_request *rq;
	struct pci_dev *pdev;
	ktime_t t0;
	long t;
	int n;

	memset(ex, 0, sizeof(*ex));
	if ((i915 = xg_i915_find(&pdev)) == NULL)
		return (-ENODEV);
	for_each_uabi_engine(engine, i915) {
		if ((n = ex->engines) >= XG_I915_MAX_ENGINES)
			break;
		ex->engines++;
		strscpy(ex->name[n], engine->name, sizeof(ex->name[n]));
		t0 = ktime_get();
		rq = intel_engine_create_kernel_request(engine);
		if (IS_ERR(rq)) {
			ex->err[n] = PTR_ERR(rq);
			continue;
		}
		i915_request_get(rq);
		i915_request_add(rq);
		t = i915_request_wait(rq, 0, msecs_to_jiffies(timeout_ms));
		ex->ns[n] = ktime_to_ns(ktime_sub(ktime_get(), t0));
		i915_request_put(rq);
		if (t < 0)
			ex->err[n] = (int)t;
		else
			ex->done++;
	}
	pci_dev_put(pdev);
	return (0);
}

/* a slot past i915's own status page users (I915_GEM_HWS_SCRATCH is only written on gen2-6) */
#define XG_HWS_SLOT	(I915_GEM_HWS_SCRATCH + 1)

int
xg_i915_store(struct xg_i915_store *sd, int timeout_ms)
{
	struct drm_i915_private *i915;
	struct intel_engine_cs *engine;
	struct i915_request *rq;
	struct pci_dev *pdev;
	u32 *cs, *slot;
	long t;
	int n;

	memset(sd, 0, sizeof(*sd));
	if ((i915 = xg_i915_find(&pdev)) == NULL)
		return (-ENODEV);
	for_each_uabi_engine(engine, i915) {
		if (!intel_engine_can_store_dword(engine))
			continue;
		if ((n = sd->engines) >= XG_I915_MAX_ENGINES)
			break;
		sd->engines++;
		strscpy(sd->name[n], engine->name, sizeof(sd->name[n]));
		sd->want[n] = 0x58670000 | (n << 8) | engine->uabi_class;
		slot = &engine->status_page.addr[XG_HWS_SLOT];
		intel_write_status_page(engine, XG_HWS_SLOT, 0);
		rq = intel_engine_create_kernel_request(engine);
		if (IS_ERR(rq)) {
			sd->err[n] = PTR_ERR(rq);
			continue;
		}
		cs = intel_ring_begin(rq, 4);
		if (IS_ERR(cs)) {
			sd->err[n] = PTR_ERR(cs);
			i915_request_add(rq);
			continue;
		}
		*cs++ = MI_STORE_DWORD_IMM_GEN4 | MI_USE_GGTT;
		*cs++ = i915_ggtt_offset(engine->status_page.vma) + XG_HWS_SLOT * sizeof(u32);
		*cs++ = 0;
		*cs++ = sd->want[n];
		intel_ring_advance(rq, cs);
		i915_request_get(rq);
		i915_request_add(rq);
		t = i915_request_wait(rq, 0, msecs_to_jiffies(timeout_ms));
		i915_request_put(rq);
		drm_clflush_virt_range(slot, sizeof(*slot));
		sd->got[n] = intel_read_status_page(engine, XG_HWS_SLOT);
		if (t < 0)
			sd->err[n] = (int)t;
		else if (sd->got[n] != sd->want[n])
			sd->err[n] = -EIO;
		else
			sd->ok++;
	}
	pci_dev_put(pdev);
	return (0);
}

/*
 * With display disabled i915 never takes over the firmware's plane, so the GGTT range the boot surface scans out of
 * is free for the next pin: once WindowServer composites into it (X6), a context or ring placed there means our
 * frame copy writes over GPU state (N-251, N-255 froze about a minute in). Reserve it, PTEs left as they are.
 */
extern struct drm_mm_node xg_bootfb_node;

int
xg_i915_reserve_bootfb(unsigned long long offset, unsigned long long size)
{
	static struct drm_mm_node node;
	struct drm_i915_private *i915;
	struct pci_dev *pdev;
	struct i915_ggtt *ggtt;
	int err;

	if ((i915 = xg_i915_find(&pdev)) == NULL)
		return (-ENODEV);
	if (drm_mm_node_allocated(&node))
		return (0);
	ggtt = to_gt(i915)->ggtt;
	offset = round_down(offset, I915_GTT_PAGE_SIZE);
	size = round_up(size, I915_GTT_PAGE_SIZE);
	/* init_ggtt normally holds it already (xg_ggtt_keep_bootfb) */
	if (drm_mm_node_allocated(&xg_bootfb_node) && xg_bootfb_node.start == offset && xg_bootfb_node.size >= size)
		return (0);
	mutex_lock(&ggtt->vm.mutex);
	err = i915_gem_gtt_reserve(&ggtt->vm, NULL, &node, size, offset, I915_COLOR_UNEVICTABLE, PIN_NOEVICT);
	mutex_unlock(&ggtt->vm.mutex);
	return (err);
}

/*
 * Scan-out without the CPU copy, step 1 (bench test): a GGTT range for a composited frame's own pages, so the display
 * plane can read it where the GPU wrote it. One drm_mm node per frame (UNEVICTABLE, 256 KiB aligned as the linear plane
 * wants), PTEs written straight into the GSM and one TLB invalidation. pat: the PAT index i915 would encode (used on
 * MTL); bits 53:52 are also set to it, as debug.xeaccel_fb_pat does on older parts, to compare coherence. Thread context.
 */
#define XG_SCANOUT_MAX 12	/* step 2 keeps up to 8 frames mapped, plus the bench test */
#define XG_SCANOUT_PAT_NONE 0xff	/* the PAT index i915 uses for I915_CACHE_NONE */
static struct drm_mm_node xg_scanout_node[XG_SCANOUT_MAX];

int
xg_i915_scanout_map(const unsigned long long *pages, unsigned int n, unsigned int pat, unsigned long long *offset)
{
	struct drm_i915_private *i915;
	struct pci_dev *pdev;
	struct i915_ggtt *ggtt;
	struct drm_mm_node *node = NULL;
	gen8_pte_t __iomem *gsm;
	intel_wakeref_t wakeref;
	unsigned int i;
	int err;

	if (!pages || !n || !offset || (pat > 3 && pat != XG_SCANOUT_PAT_NONE))
		return (-EINVAL);
	if ((i915 = xg_i915_find(&pdev)) == NULL)
		return (-ENODEV);
	if (pat == XG_SCANOUT_PAT_NONE)
		pat = i915_gem_get_pat_index(i915, I915_CACHE_NONE);
	ggtt = to_gt(i915)->ggtt;
	wakeref = intel_runtime_pm_get(&i915->runtime_pm);	/* the invalidation writes GT registers */
	mutex_lock(&ggtt->vm.mutex);
	for (i = 0; i < XG_SCANOUT_MAX && !node; i++)
		if (!drm_mm_node_allocated(&xg_scanout_node[i]))
			node = &xg_scanout_node[i];
	err = node ? i915_gem_gtt_insert(&ggtt->vm, NULL, node, (u64)n * I915_GTT_PAGE_SIZE, SZ_256K,
	    I915_COLOR_UNEVICTABLE, 0, ggtt->vm.total, PIN_NOEVICT) : -ENOSPC;
	if (err == 0) {
		gsm = (gen8_pte_t __iomem *)ggtt->gsm + node->start / I915_GTT_PAGE_SIZE;
		for (i = 0; i < n; i++)
			writeq(ggtt->vm.pte_encode(pages[i] & ~0xfffULL, pat, 0) | ((u64)pat << 52), &gsm[i]);
		(void)readq(&gsm[n - 1]);
		ggtt->invalidate(ggtt);
		*offset = node->start;
	}
	mutex_unlock(&ggtt->vm.mutex);
	intel_runtime_pm_put(&i915->runtime_pm, wakeref);
	pci_dev_put(pdev);
	return (err);
}

/* takes the range back: PTEs to the scratch page, node freed; the plane must no longer read it */
int
xg_i915_scanout_unmap(unsigned long long offset)
{
	struct drm_i915_private *i915;
	struct pci_dev *pdev;
	struct i915_ggtt *ggtt;
	intel_wakeref_t wakeref;
	unsigned int i;
	int err = -ENOENT;

	if ((i915 = xg_i915_find(&pdev)) == NULL)
		return (-ENODEV);
	ggtt = to_gt(i915)->ggtt;
	wakeref = intel_runtime_pm_get(&i915->runtime_pm);
	mutex_lock(&ggtt->vm.mutex);
	for (i = 0; i < XG_SCANOUT_MAX; i++) {
		struct drm_mm_node *node = &xg_scanout_node[i];
		if (!drm_mm_node_allocated(node) || node->start != offset)
			continue;
		ggtt->vm.clear_range(&ggtt->vm, node->start, node->size);
		ggtt->invalidate(ggtt);
		drm_mm_remove_node(node);
		err = 0;
		break;
	}
	mutex_unlock(&ggtt->vm.mutex);
	intel_runtime_pm_put(&i915->runtime_pm, wakeref);
	pci_dev_put(pdev);
	return (err);
}

/*
 * what Linux shows in /sys/class/drm/card0/gt/gt0/{act,cur,min,max,boost,RP0,RP1,RPn}_freq_mhz, and the three
 * it lets root write, through the same intel_rps calls as intel_gt_sysfs_pm.c. With GuC SLPC these go to SLPC.
 */
#include "gt/intel_rps.h"
#include "gt/uc/intel_guc_slpc.h"

int
xg_i915_freq(char *buf, unsigned long len)
{
	struct drm_i915_private *i915;
	struct pci_dev *pdev;
	struct intel_rps *rps;

	if ((i915 = xg_i915_find(&pdev)) == NULL)
		return (snprintf(buf, len, "no i915"), -ENODEV);
	rps = &to_gt(i915)->rps;
	snprintf(buf, len, "act %u cur %u min %u max %u boost %u RP0 %u RP1 %u RPn %u slpc %d waiters %d",
	    intel_rps_read_actual_frequency(rps), intel_rps_get_requested_frequency(rps),
	    intel_rps_get_min_frequency(rps), intel_rps_get_max_frequency(rps), intel_rps_get_boost_frequency(rps),
	    intel_rps_get_rp0_frequency(rps), intel_rps_get_rp1_frequency(rps), intel_rps_get_rpn_frequency(rps),
	    intel_uc_uses_guc_slpc(&to_gt(i915)->uc) ? 1 : 0,
	    intel_uc_uses_guc_slpc(&to_gt(i915)->uc) ? atomic_read(&to_gt(i915)->uc.guc.slpc.num_waiters) :
	    atomic_read(&rps->num_waiters));
	pci_dev_put(pdev);
	return (0);
}

/* Time each kind of engine was busy since boot, from the GuC's own accounting (what intel_gpu_top shows). A sleeping GPU is
 * not woken: its counters do not move. busy_ns: render, copy, video, video enhance, compute. mem = pages held by GEM objects
 * that are not pinned (i915's shrinker count), in bytes. */
int
xg_i915_busy(unsigned long long *now_ns, unsigned long long busy_ns[5], unsigned long long *mem)
{
	struct drm_i915_private *i915;
	struct intel_engine_cs *engine;
	enum intel_engine_id id;
	struct pci_dev *pdev;
	struct intel_gt *gt;
	unsigned int i;
	ktime_t now;

	if ((i915 = xg_i915_find(&pdev)) == NULL)
		return (-ENODEV);
	memset(busy_ns, 0, 5 * sizeof(*busy_ns));
	for_each_gt(gt, i915, i)
		for_each_engine(engine, gt, id) {
			static const signed char slot[] = { [RENDER_CLASS] = 0, [COPY_ENGINE_CLASS] = 1, [VIDEO_DECODE_CLASS] = 2,
			    [VIDEO_ENHANCEMENT_CLASS] = 3, [COMPUTE_CLASS] = 4 };

			if (engine->class < ARRAY_SIZE(slot) && engine->class != OTHER_CLASS && intel_engine_supports_stats(engine))
				busy_ns[slot[engine->class]] += ktime_to_ns(intel_engine_get_busy_time(engine, &now));
		}
	*now_ns = ktime_to_ns(ktime_get());
	*mem = READ_ONCE(i915->mm.shrink_memory);
	pci_dev_put(pdev);
	return (0);
}

/* XeGfxAccel's floor while the desktop's frames are late: mhz 0 only reads. *was = the minimum before, *top = RP0 (MHz) */
int
xg_i915_gt_min(unsigned int mhz, unsigned int *was, unsigned int *top)
{
	struct drm_i915_private *i915;
	struct pci_dev *pdev;
	struct intel_rps *rps;
	int err = 0;

	if ((i915 = xg_i915_find(&pdev)) == NULL)
		return (-ENODEV);
	rps = &to_gt(i915)->rps;
	*was = intel_rps_get_min_frequency(rps);
	*top = intel_rps_get_rp0_frequency(rps);
	if (mhz)
		err = intel_rps_set_min_frequency(rps, mhz);
	pci_dev_put(pdev);
	return (err);
}

/* which: 0 min, 1 max, 2 boost (MHz), as writing min_freq_mhz, max_freq_mhz, boost_freq_mhz */
int
xg_i915_set_freq(int which, unsigned int mhz)
{
	struct drm_i915_private *i915;
	struct pci_dev *pdev;
	struct intel_rps *rps;
	int err;

	if ((i915 = xg_i915_find(&pdev)) == NULL)
		return (-ENODEV);
	rps = &to_gt(i915)->rps;
	err = which == 0 ? intel_rps_set_min_frequency(rps, mhz) : which == 1 ? intel_rps_set_max_frequency(rps, mhz) :
	    intel_rps_set_boost_frequency(rps, mhz);
	pci_dev_put(pdev);
	printf("xegfx: %s_freq_mhz = %u -> %d\n", which == 0 ? "min" : which == 1 ? "max" : "boost", mhz, err);
	return (err);
}
