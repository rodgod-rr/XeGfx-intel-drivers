/*
 * XeGfx page cost counters (debug.xegfx_pages): calls, wall time, pages, calls over 4 ms and the longest call of each
 * place where GEM objects get their pages, so the slow kind shows (animation stutter, 0.1.3).
 * Plain C types: included by the shim (FreeBSD and XNU sides) and by the i915 overlay.
 * <wtl> project: xegfx </wtl>
 */
#ifndef _XG_PGSTAT_H_
#define _XG_PGSTAT_H_
#ifdef __cplusplus
extern "C" {
#endif

enum {
	XG_PG_VP_SHMEM,		/* i915_vma_get_pages: first pages of a shmem (GEM_CREATE) object */
	XG_PG_VP_USERPTR,	/* ... of a userptr object (normally already done in lookup) */
	XG_PG_VP_OTHER,		/* ... of any other object (dmabuf, internal, stolen) */
	XG_PG_UP_HOLD,		/* userptr submit_init: pin_user_pages_fast (vm_fault_quick_hold_pages) */
	XG_PG_UP_SG,		/* userptr submit_init: get_pages (sg table + dma map) */
	XG_PG_HOLD_IOKIT,	/* vm_fault_quick_hold_pages: IOKit wiring and physical addresses */
	XG_PG_HOLD_RUNS,	/* vm_fault_quick_hold_pages: one-page user runs */
	XG_PG_OBJ_ALLOC,	/* object page allocation (xg_vm_alloc_obj: IOKit allocation + insert); pages counted */
	XG_PG_RUN_FREE,		/* page run destroyed (IOKit release); pages counted */
	XG_PG_POOL_TAKE,	/* chunk taken from the zeroed pool (no IOKit, no zeroing in the caller) */
	XG_PG_POOL_ZERO,	/* pool thread: a recycled chunk zeroed */
	XG_PG_POOL_NEW,		/* pool thread: a new chunk allocated and zeroed */
	XG_PG_CHUNK_DIRECT,	/* pool empty: contiguous chunk searched by the caller, inside its execbuf (tries, NULL too) */
	XG_PG_PAGE_SINGLE,	/* one page for an object, no chunk (also counts its fallback use) */
	XG_PG_HOLD_SEGS,	/* user holds: "pages" is the number of physically contiguous stretches */
	XG_PG_HOLD_BLOCK,	/* user holds made in blocks (xg_hold.h): "pages" is the number of runs */
	XG_PG_N
};

struct xg_pgstat {
	unsigned long long calls, ns, pages, slow, max;
};

extern struct xg_pgstat xg_pgstat[XG_PG_N];

/* monotonic nanoseconds (mach_absolute_time is in ns on x86) */
unsigned long long xg_pgstat_now(void);

static inline void
xg_pgstat_add(int k, unsigned long long t0, unsigned long long pages)
{
	struct xg_pgstat *s = &xg_pgstat[k];
	unsigned long long d = xg_pgstat_now() - t0;

	__atomic_fetch_add(&s->calls, 1, __ATOMIC_RELAXED);
	__atomic_fetch_add(&s->ns, d, __ATOMIC_RELAXED);
	__atomic_fetch_add(&s->pages, pages, __ATOMIC_RELAXED);
	if (d > 4000000ull)
		__atomic_fetch_add(&s->slow, 1, __ATOMIC_RELAXED);
	if (d > __atomic_load_n(&s->max, __ATOMIC_RELAXED))
		__atomic_store_n(&s->max, d, __ATOMIC_RELAXED);	/* a lost race only loses one maximum */
}

/* pages per object page chunk (debug.xegfx_vm_chunk; 0 or 1 = one IOKit allocation per page, the old way) */
extern int xg_vm_chunk;
/*
 * debug.xegfx_vm_guard (on by default; -xegfxnovmguard or 0 = off): with the pool on, a caller that finds it empty takes single pages and
 * never searches for contiguous memory, and the pool thread refills from 3/4 of the cap instead of half. With memory
 * nearly full that search held WindowServer's execbuf for seconds (G15, 16 GB, 15.7 s without a frame).
 */
extern int xg_vm_guard;
/* debug.xegfx_hold_block (on by default; -xegfxnoholdblock or 0 = off): user pages held in batches (xg_hold.h) */
extern int xg_vm_hold_block;
static inline unsigned long
xg_vm_pool_low(unsigned long cap, int guard)
{
	return (guard ? cap - cap / 4 : cap / 2);
}
/* pool size with -xegfxvmguard: 1/64 of the memory, 64 to 256 MB */
static inline int
xg_vm_pool_auto_mb(unsigned long long mem)
{
	unsigned long long mb = mem >> 26;

	return (mb < 64 ? 64 : mb > 256 ? 256 : (int)mb);
}
/* zeroed chunk pool (debug.xegfx_vm_pool, MB; 0 = off): set the cap, read the state */
int xg_vm_pool_set(int mb);
void xg_vm_pool_info(int *mb, unsigned long *clean, unsigned long *dirty);
/* boot defaults: chunk 16 and pool 64 MB, both off with the boot-arg -xegfxnochunk (start stage 1);
 * -xegfxnovmguard leaves xg_vm_guard off; -xegfxvmguard sizes the pool by the memory */
void xg_vm_defaults(void);
int xg_vm_x_boot_flag(const char *name);

#ifdef __cplusplus
}
#endif
#endif
