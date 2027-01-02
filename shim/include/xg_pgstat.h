/*
 * XeGfx page cost counters (debug.xegfx_pages): calls, wall time, pages, calls over 4 ms and the longest call of each
 * place where GEM objects get their pages, so the slow kind shows (animation stutter, 0.1.3). "of": pages of the longest.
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
	XG_PG_SG_TABLE,		/* shmem_sg_alloc_table: the list itself, one entry per page */
	XG_PG_SG_PAGES,		/* ... its loop over the pages (obj_alloc and sg_shrink are inside) */
	XG_PG_SG_SHRINK,	/* ... i915_gem_shrink, when a page could not be had */
	XG_PG_SG_TRIM,		/* ... the list copied to its real size */
	XG_PG_SG_MAP,		/* shmem_get_pages: the list handed to the DMA code */
	XG_PG_SG_FREE,		/* shmem_sg_free_table: the pages given back to the object */
	XG_PG_OBJ_FREE,		/* a GEM object's pages freed with it */
	XG_PG_POOL_DIRTY,	/* pool without zeroed chunks: a freed one zeroed by the caller (loose chunks) */
	XG_PG_N
};

struct xg_pgstat {
	unsigned long long calls, ns, pages, slow, max, maxpages;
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
	if (d > __atomic_load_n(&s->max, __ATOMIC_RELAXED)) {
		__atomic_store_n(&s->max, d, __ATOMIC_RELAXED);	/* a lost race only loses one maximum */
		__atomic_store_n(&s->maxpages, pages, __ATOMIC_RELAXED);
	}
}

/* pages per object page chunk (debug.xegfx_vm_chunk; 0 or 1 = one IOKit allocation per page, the old way) */
extern int xg_vm_chunk;
/*
 * debug.xegfx_vm_guard (on by default; 0 = off): with the pool on, a caller that finds it empty takes single pages and
 * never searches for contiguous memory, and the pool thread refills from 3/4 of the cap instead of half. With memory
 * nearly full that search held WindowServer's execbuf for seconds (G15, 16 GB, 15.7 s without a frame).
 */
extern int xg_vm_guard;
/* debug.xegfx_hold_block (on by default; 0 = off): user pages held in batches (xg_hold.h) */
extern int xg_vm_hold_block;
/* debug.xegfx_vm_stretch (on by default; 0 = off): i915 takes and gives back an object's pages a run at
 * a time (xg_stretch.h) */
extern int xg_vm_stretch;
/* the kernel's own mappings of pages the shim did not allocate (xg_vm_phys_to_kva): now, made, given back, found over new memory, of no run */
extern unsigned int xg_vm_kept_n;
extern unsigned long xg_vm_kept_made, xg_vm_kept_back, xg_vm_kept_over, xg_vm_kept_other;
/* debug.xegfx_vm_loose (off by default; -xegfxvmloose or 1 = on): the pages of a chunk from anywhere in memory (xg_loose.h) */
extern int xg_vm_loose;
extern unsigned long xg_vm_loose_made, xg_vm_loose_parts;
int xg_vm_loose_set(int on);
/* debug.xegfx_vm_trace (off by default; -xegfxvmtrace), a test: memory given back is held for 10 s and looked at (xg_vmtrace.h) */
extern int xg_vm_trace;
extern unsigned long xg_vm_trace_seen, xg_vm_trace_bad, xg_vm_trace_pages;
int xg_vm_trace_set(int on);
/* debug.xegfx_vm_kpages (256 by default; 0 = off): freed single pages of kernel memory kept for the next caller */
extern int xg_vm_kpages;
int xg_vm_kpages_set(int n);
struct vm_page;
struct vm_object;
struct xg_vm_seg { struct vm_page *m; unsigned long n; };	/* n pages from m on, next to each other in memory */
int xg_vm_obj_stretches(struct vm_object *object, unsigned long pindex, unsigned long max, unsigned long maxseg,
    struct xg_vm_seg *seg, int nseg);
unsigned long xg_vm_put_stretch(unsigned long pa, unsigned long max, int dirty, int accessed);
static inline unsigned long
xg_vm_pool_low(unsigned long cap, int guard)
{
	return (guard ? cap - cap / 4 : cap / 2);
}
/* the most the pool grows to with a large desktop: 1/64 of the memory, 64 to 256 MB */
static inline int
xg_vm_pool_auto_mb(unsigned long long mem)
{
	unsigned long long mb = mem >> 26;

	return (mb < 64 ? 64 : mb > 256 ? 256 : (int)mb);
}
/* pool size for a desktop of w x h: room for four pictures of it at 4 bytes a pixel, in steps of 16 MB, and never more
 * than 1/64 of the memory. New windows ask for their pages by the picture: 64 MB held eight of 1920x1080 and only two of
 * 3840x2160, and past that a page cost 12 us instead of 0.6 (G15, 2026-12-25). 0 for a size that makes no sense */
static inline int
xg_vm_pool_desk_mb(unsigned long long w, unsigned long long h, unsigned long long mem)
{
	unsigned long long mb;
	int top = xg_vm_pool_auto_mb(mem);

	if (w == 0 || h == 0 || w > 16384 || h > 16384)
		return (0);
	mb = (w * h * 16 + (1ull << 20) - 1) >> 20;
	mb = (mb + 15) & ~15ull;
	return (mb > (unsigned long long)top ? top : (int)mb);
}
/* zeroed chunk pool (debug.xegfx_vm_pool, MB; 0 = off): set the cap, read the state */
int xg_vm_pool_set(int mb);
/* the size by hand, which then stays; -1 = follow the desktop again (the default) */
int xg_vm_pool_hand(int mb);
/* the desktop's size now: the pool grows for a large one and goes back to the boot size after it */
void xg_vm_pool_desktop(unsigned int w, unsigned int h);
void xg_vm_pool_info(int *mb, unsigned long *clean, unsigned long *dirty);
/* boot defaults: chunk 16 and pool 64 MB, both off with the boot-arg -xegfxnochunk (start stage 1). */
void xg_vm_defaults(void);
int xg_vm_x_boot_flag(const char *name);

#ifdef __cplusplus
}
#endif
#endif
