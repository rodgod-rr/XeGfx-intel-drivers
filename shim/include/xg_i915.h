/* XeGfx: what stages 4 and 5 ask i915 after its attach (xkpi/src/i915/xg_i915_exec.c). Plain C types only, so
 * the kext side can include it.
 * <wtl> project: xegfx | author: watchthelight </wtl> */
#ifndef _XG_I915_H_
#define _XG_I915_H_
#ifdef __cplusplus
extern "C" {
#endif

#define XG_I915_MAX_ENGINES	16

struct xg_i915_state {
	int		gts;		/* GTs i915 brought up (MTL/ARL: primary and media) */
	int		wedged;		/* bit n: GT n is wedged, so probe "passed" but nothing will run */
	int		guc_status;	/* enum intel_uc_fw_status of GT 0; 10 is RUNNING */
	int		huc_status;
	int		gsc_status;
	int		guc_submission;	/* 1 when requests go through the GuC */
	unsigned int	guc_ver;	/* major << 16 | minor << 8 | patch of the loaded image */
	int		engines;	/* uabi engines */
	int		render_minor;	/* -1 without a render node */
};

struct xg_i915_exec {
	int		engines;
	int		done;		/* requests that completed inside the timeout */
	char		name[XG_I915_MAX_ENGINES][16];
	long long	ns[XG_I915_MAX_ENGINES];	/* add to completion */
	int		err[XG_I915_MAX_ENGINES];	/* 0, or the negative errno of create or wait */
};

struct xg_i915_store {
	int		engines;	/* engines tried (i915 says they can store a dword) */
	int		ok;		/* engines whose write the CPU read back */
	char		name[XG_I915_MAX_ENGINES][16];
	unsigned int	want[XG_I915_MAX_ENGINES];
	unsigned int	got[XG_I915_MAX_ENGINES];
	int		err[XG_I915_MAX_ENGINES];
};

/* all return 0 with the report filled, or -ENODEV when no i915 device is bound */
int xg_i915_state(struct xg_i915_state *st);
/* I-116 A/B: 1 keeps every GT awake (wakeref), 2 also holds forcewake on all domains; the GT count, or -ENODEV */
int xg_i915_gtawake(int level);
/* Linux's gt_*_freq_mhz sysfs files: a one-line report, and writes to min (0), max (1) or boost (2), in MHz */
int xg_i915_freq(char *buf, unsigned long len);
int xg_i915_set_freq(int which, unsigned int mhz);
int xg_i915_busy(unsigned long long *now_ns, unsigned long long busy_ns[5], unsigned long long *mem);
int xg_i915_gt_min(unsigned int mhz, unsigned int *was, unsigned int *top);
/* one kernel-context request per uabi engine, each waited for at most timeout_ms; sleeps */
int xg_i915_exec(struct xg_i915_exec *ex, int timeout_ms);
/* install the GEM map ioctls ('N' 0x40/0x41, NullMoth's Darwin libdrm ABI) on the DRM nodes */
void xg_i915_map_init(void);
/* every engine writes a value into its own status page with MI_STORE_DWORD_IMM through the GGTT; the CPU reads it */
int xg_i915_store(struct xg_i915_store *sd, int timeout_ms);
struct xg_i915_stress {
	long long		ms;		/* run time */
	unsigned long long	batches;	/* batches that finished with the right result */
	unsigned long long	walkers;
	int			failed_slot;
	int			fence_error;	/* error i915 left on the failed request */
	unsigned int		bad_qwords;	/* wrong 8-byte words in the failed batch's output */
	unsigned int		postsync;	/* last post-sync value it wrote (32 = all walkers) */
	unsigned int		resets;		/* full GPU resets during the run */
	unsigned int		engine_resets;	/* render engine resets during the run */
};

/* GPGPU walker load on the render engine for about 'seconds'; 0, or the negative errno of the first failure
 * (-ETIME hung, -EIO reset, -EILSEQ wrong data); sleeps */
int xg_i915_stress(struct xg_i915_stress *st, int seconds);
/* the GPU down before a system sleep and up after it, as Linux does it (xkpi/src/i915/xg_i915_pm.c). suspend: 0, or a
 * negative errno with the GPU left running (still busy after 5 s); reset 1 also resets the whole GPU, for a test while
 * awake. resume follows in both cases: new submissions wait for it, and a GPU that was left on and lost its power (S3) is
 * set up again. leave: nobody took it down. cut: does to it what S3 does, for a test. Thread context, all sleep */
int xg_i915_pm_suspend(int reset);
int xg_i915_pm_resume(void);
void xg_i915_pm_leave(void);
int xg_i915_pm_cut(void);
int xg_i915_pm_down(void);
int xg_i915_pm_info(char *buf, unsigned long len);
/* a look from a timer, for the recorder (xg_box.h): no lock, no wait, the GPU is not woken and not touched while it sleeps. All
 * zero until xg_i915_map_init(), which calls peek_init */
struct xg_i915_peek {
	int		users, exec;	/* runtime references (very negative: closed for a sleep) and submissions inside */
	int		g2h;		/* answers the GuC still owes */
	int		awake, down;
	unsigned int	mhz, resets;
};
void xg_i915_peek(struct xg_i915_peek *p);
void xg_i915_peek_init(void);
/* a GPU that i915 gave up on after a failed reset is started again when somebody asks for it: at most this many times in ten
 * minutes (0 = never). wedge: give it up on purpose, for a test; 0 or a negative errno */
extern int xg_revive_max;
int xg_i915_wedge(void);
void xg_revive_kick(void);	/* somebody got an EIO: if the GPU was given up, start it again from a worker. May sleep */
/* keep i915 off the GGTT range the boot surface scans out of (Hybrid, display disabled); 0 or a negative errno */
int xg_i915_reserve_bootfb(unsigned long long offset, unsigned long long size);
/* a GGTT range (256 KiB aligned) over these physical pages for the display plane, PAT index pat (0-3); *offset set.
 * (0xff: the index i915 uses for I915_CACHE_NONE). 0 or a negative errno; thread context, takes the GGTT mutex */
int xg_i915_scanout_map(const unsigned long long *pages, unsigned int n, unsigned int pat, unsigned long long *offset);
int xg_i915_scanout_unmap(unsigned long long offset);

#ifdef __cplusplus
}
#endif
#endif
