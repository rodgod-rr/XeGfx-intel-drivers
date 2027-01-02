/*
 * XeGfx: FreeBSD VM pages, objects, pmap and kernel VA for drm-kmod and LinuxKPI on XNU (design: docs/xg_vm.md).
 * <wtl> project: xegfx | author: watchthelight </wtl>
 */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/kernel.h>
#include <sys/malloc.h>
#include <sys/lock.h>
#include <sys/mutex.h>
#include <sys/rwlock.h>
#include <sys/sx.h>
#include <sys/proc.h>
#include <sys/refcount.h>
#include <sys/sleepqueue.h>
#include <sys/sglist.h>
#include <sys/taskqueue.h>
#include <sys/fbio.h>
#include <machine/atomic.h>
#include <machine/cpufunc.h>

/* pctrie's lock-free (SMR) lookups are not used on XNU; the locked API below is FreeBSD's own code */
#define	_SYS_SMR_H_
#include <sys/_smr.h>
#include <sys/smr_types.h>
void xg_unimpl(const char *name) __dead2;
static inline void smr_enter(smr_t smr) { xg_unimpl("smr_enter (lock-free pctrie lookup)"); }
static inline void smr_exit(smr_t smr) { }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wimplicit-int-conversion"
#pragma clang diagnostic ignored "-Wconditional-uninitialized"
#include <kern/subr_pctrie.c>
#pragma clang diagnostic pop

/* machine/pmap.h inlines (invlpg, PCID) read per-CPU fields the shim has no use for; they are never called here */
#define	XG_PCPU_pcid_invlpg_workaround()	0
#define	XG_PCPU_zpcpu_offset()			0
#include <vm/vm.h>
#include <vm/vm_param.h>
#include <vm/pmap.h>
#include <vm/vm_extern.h>
#include <vm/vm_kern.h>
#include <vm/vm_map.h>
#include <vm/vm_object.h>
#include <vm/vm_page.h>
#include <vm/vm_pager.h>
#include <vm/vm_pageout.h>
#include <vm/vm_phys.h>
#include <vm/vm_radix.h>
#include <vm/swap_pager.h>
#include <vm/uma.h>
#include <dev/vt/vt.h>
#include "xg_vm_xnu.h"
#include "xg_pgstat.h"
#include "xg_vmap.h"

static MALLOC_DEFINE(M_XGVM, "xgvm", "XeGfx VM shim");

struct xg_pgstat xg_pgstat[XG_PG_N];	/* debug.xegfx_pages */
int xg_vm_chunk;			/* debug.xegfx_vm_chunk: pages per object page chunk, 0 = off */
int xg_vm_hold_block = 1;	/* debug.xegfx_hold_block: user pages held in blocks (xg_hold.h); 0 = one by one */
int xg_vm_kpages;		/* debug.xegfx_vm_kpages: freed single pages of kernel memory kept for the next caller (0 = none) */
int xg_vm_stretch;		/* debug.xegfx_vm_stretch: 1 = the pages of an object in stretches (xg_stretch.h); 0 = one by one */
int xg_vm_loose;		/* debug.xegfx_vm_loose: 1 = the pages of a chunk need not be next to each other in memory (xg_loose.h) */
int xg_vm_guard;			/* debug.xegfx_vm_guard: 1 (set at start) = no contiguous search in the caller, earlier refill */

/* ---- globals FreeBSD and LinuxKPI read directly ---- */
struct kva_layout_s kva_layout;
long physmem;
struct vm_object kernel_object_store;
struct proc *pageproc;		/* no page daemon: curproc is never pageproc */

static const struct pagerops xg_vm_nullpager;
/* no pager methods: inline helpers such as vm_pager_page_unswapped find NULL and do nothing */
const struct pagerops *pagertab[16] = { [0 ... 15] = &xg_vm_nullpager };

/* no vt(4): an empty console device whose framebuffer drm_os_freebsd may freeze and unfreeze */
static struct fb_info xg_vm_fb;
static struct vt_device xg_vm_vd = { .vd_softc = &xg_vm_fb };
struct vt_device *main_vd = &xg_vm_vd;

/* XNU x86_64 kernel VA and user VA limits */
#define	XG_VM_KM_LOW	0xffffff8000000000ul
#define	XG_VM_KM_HIGH	0xfffffffffffff000ul
#define	XG_VM_MAXUSER	0x00007ffffffff000ul

/*
 * Physical page runs. Every page the shim hands out lives in a run: one IOKit allocation (or a registered fictitious
 * range) with its struct vm_page array, so m + i is the next physical page as FreeBSD callers expect (not in a loose chunk
 * of an object: xg_loose.h). Runs sit in a pctrie keyed by physical address; PHYS_TO_VM_PAGE is a less-or-equal lookup.
 */
#define	XG_RUN_PAGES	1	/* vm_page_alloc*: CPU access through the DMAP */
#define	XG_RUN_KMEM	2	/* kmem_alloc_contig: also has a kernel mapping */
#define	XG_RUN_FICT	3	/* vm_phys_fictitious_reg_range: device memory, no backing */
#define	XG_RUN_USER	4	/* wired pages of a process (vm_fault_quick_hold_pages, X5): one, or a block (xg_hold.h) */
#define	XG_RUN_PART	5	/* in the table for a stretch of a loose chunk, which is a PAGES run (xg_loose.h) */

/* one IOKit wiring of a user range; every page run made from it holds a reference, the last one unwires the range */
struct xg_vm_hold {
	volatile u_int	refs;
	xg_vm_xmem_t	xm;
};

struct xg_vm_run {
	uint64_t	pa;		/* trie key */
	u_long		npages;
	volatile u_long	nlive;		/* pages not freed yet */
	int		kind;
	xg_vm_xmem_t	xm;
	char		*kva;		/* the IOKit allocation's kernel mapping */
	union {
		struct xg_vm_hold *hold;	/* USER, one page */
		struct xg_vm_run *part;	/* PAGES: a loose chunk's stretches, else NULL */
		struct xg_vm_run *whole;	/* PART: the chunk */
	};
	struct xg_vm_slab *slab;	/* USER, block: the memory this run is cut from */
	struct xg_vm_run *pnext;	/* zeroed chunk pool list */
	uint64_t	tr_at;		/* xg_vmtrace.h: when its last user let go */
	bool		tr_bad;
	struct vm_page	pages[];
};

/* kernel VA the shim made: kmem_alloc_contig, pmap_mapdev_attr and kva_alloc ranges, keyed by address */
#define	XG_KM_KMEM	1
#define	XG_KM_DEV	2
#define	XG_KM_KVA	3
#define	XG_KM_PAGES	4	/* a page run's mapping: what PHYS_TO_DMAP returns for its pages */
#define	XG_KM_PMAP	5	/* a kept one-page mapping of a physical page the shim did not allocate */

struct xg_vm_sub {			/* one pmap_qenter mapping inside a kva_alloc range */
	struct xg_vm_sub *next;
	vm_offset_t	va;
	int		npages;
	xg_vm_xmem_t	xm;
};

struct xg_vm_kmap {
	uint64_t	kva;		/* trie key */
	vm_size_t	size;
	int		kind;
	vm_paddr_t	pa;		/* KMEM, DEV */
	xg_vm_xmem_t	xm;		/* allocation, mapping or reservation */
	struct xg_vm_run *run;		/* KMEM */
	vm_paddr_t	*pas;		/* KVA: page entered in each slot, 0 when empty */
	struct xg_vm_sub *subs;		/* KVA */
};

static struct mtx xg_vm_mtx;		/* both tries and the kva sub lists */
static struct pctrie xg_vm_runs;
static struct pctrie xg_vm_kmaps;
static struct sx xg_vm_devsx;		/* device pager objects by handle */
static TAILQ_HEAD(, vm_object) xg_vm_devobjs = TAILQ_HEAD_INITIALIZER(xg_vm_devobjs);
static volatile u_long xg_vm_npages;	/* pages the shim holds, for vm_free_count */
static volatile u_int xg_vm_state;	/* 0 cold, 1 initialising, 2 up */

static void *
xg_vm_node_alloc(struct pctrie *ptree)
{
	void *n = malloc(pctrie_node_size(), M_XGVM, M_NOWAIT);

	if (n != NULL)
		pctrie_zone_init(n, 0, 0);
	return (n);
}

static void
xg_vm_node_free(struct pctrie *ptree, void *node)
{
	free(node, M_XGVM);
}

PCTRIE_DEFINE(XG_VM_RUN, xg_vm_run, pa, xg_vm_node_alloc, xg_vm_node_free);
PCTRIE_DEFINE(XG_VM_KMAP, xg_vm_kmap, kva, xg_vm_node_alloc, xg_vm_node_free);

/* physical page -> kept kernel mapping, for PHYS_TO_DMAP of pages outside the shim's runs */
struct xg_vm_pmap {
	uint64_t	pa;		/* trie key, page aligned */
	void		*kva;
	xg_vm_xmem_t	xm;
	struct xg_vm_kmap *km;		/* its entry in xg_vm_kmaps, NULL when that had no memory */
	struct xg_vm_pmap *next;	/* taken out, on the way to xg_vm_kept_release */
};
PCTRIE_DEFINE(XG_VM_PMAP, xg_vm_pmap, pa, xg_vm_node_alloc, xg_vm_node_free);
static struct pctrie xg_vm_pmaps;
/* kept mappings: now, made, given back, found over memory IOKit gave to a new run, made for a page of no run */
u_int xg_vm_kept_n;
u_long xg_vm_kept_made, xg_vm_kept_back, xg_vm_kept_over, xg_vm_kept_other;
static struct xg_vm_pmap *xg_vm_kept_take(vm_paddr_t pa, u_long npages);
static void xg_vm_kept_release(struct xg_vm_pmap *p);
static int xg_vm_kmap_insert(struct xg_vm_kmap *k);
static struct xg_vm_kmap *xg_vm_kmap_find_locked(vm_offset_t va);
static struct xg_vm_kmap *xg_vm_kmap_take(vm_offset_t kva, int kind);
void linux_free_pages(struct vm_page *page, unsigned int order);	/* LinuxKPI's struct page is vm_page */

/* object page tries (vm_radix.h) */
void *
vm_radix_node_alloc(struct pctrie *ptree)
{
	return (xg_vm_node_alloc(ptree));
}

void
vm_radix_node_free(struct pctrie *ptree, void *node)
{
	xg_vm_node_free(ptree, node);
}

static void
xg_vm_object_init(vm_object_t obj, objtype_t type, vm_pindex_t size)
{
	rw_init(&obj->lock, "vmobject");
	vm_radix_init(&obj->rtree);
	LIST_INIT(&obj->shadow_head);
	obj->type = type;
	obj->size = size;
	obj->ref_count = 1;
	obj->memattr = VM_MEMATTR_DEFAULT;
	switch (type) {
	case OBJT_DEVICE:
	case OBJT_SG:
		obj->flags = OBJ_FICTITIOUS | OBJ_UNMANAGED;
		break;
	case OBJT_MGTDEVICE:
		obj->flags = OBJ_FICTITIOUS;
		break;
	case OBJT_PHYS:
		obj->flags = OBJ_UNMANAGED;
		break;
	case OBJT_SWAP:
		obj->flags = OBJ_SWAP;
		break;
	default:
		obj->flags = 0;
		break;
	}
}

static void
xg_vm_setup(void)
{
	mtx_init(&xg_vm_mtx, "xgvm", NULL, MTX_DEF);
	sx_init(&xg_vm_devsx, "xgvmdev");
	pctrie_init(&xg_vm_runs);
	pctrie_init(&xg_vm_kmaps);
	pctrie_init(&xg_vm_pmaps);
	/* no direct map: PHYS_TO_DMAP and friends are lookups (shim machine/vmparam.h, xg_vm_phys_to_kva) */
	kva_layout.dmap_low = 0;
	kva_layout.dmap_high = 0;
	kva_layout.km_low = XG_VM_KM_LOW;
	kva_layout.km_high = XG_VM_KM_HIGH;
	kva_layout.kva_min = XG_VM_KM_LOW;
	kva_layout.kva_max = XG_VM_KM_HIGH;
	physmem = (long)atop(xg_vm_x_memsize());
	xg_vm_object_init(&kernel_object_store, OBJT_PHYS, atop(XG_VM_KM_HIGH - XG_VM_KM_LOW));
}

/* idempotent; the kext start calls it, every entry point below checks it */
void
xg_vm_init(void)
{
	if (atomic_load_acq_int(&xg_vm_state) == 2)
		return;
	if (atomic_cmpset_int(&xg_vm_state, 0, 1)) {
		xg_vm_setup();
		atomic_store_rel_int(&xg_vm_state, 2);
		return;
	}
	while (atomic_load_acq_int(&xg_vm_state) != 2)
		cpu_spinwait();
}

static int
xg_vm_cache(vm_memattr_t ma)
{
	switch (ma) {
	case VM_MEMATTR_WRITE_COMBINING:
		return (XG_VM_CACHE_WC);
	case VM_MEMATTR_UNCACHEABLE:
	case VM_MEMATTR_WEAK_UNCACHEABLE:
		return (XG_VM_CACHE_UC);
	case VM_MEMATTR_WRITE_THROUGH:
		return (XG_VM_CACHE_WT);
	case VM_MEMATTR_WRITE_BACK:
		return (XG_VM_CACHE_WB);
	default:
		return (XG_VM_CACHE_DEFAULT);
	}
}

/* ---- busy lock and wiring (vm_page.c semantics, no page queues: nothing is ever paged out) ---- */
static void
xg_vm_wakeup(void *chan)
{
	sleepq_lock(chan);
	sleepq_broadcast(chan, SLEEPQ_SLEEP, 0, 0);
	sleepq_release(chan);
}

static bool
xg_vm_tryxbusy(vm_page_t m)
{
	return (atomic_cmpset_acq_int(&m->busy_lock, VPB_UNBUSIED, VPB_CURTHREAD_EXCLUSIVE) != 0);
}

static bool
xg_vm_trysbusy(vm_page_t m)
{
	u_int x = atomic_load_int(&m->busy_lock);

	for (;;) {
		if ((x & VPB_BIT_SHARED) == 0)
			return (false);
		if (atomic_fcmpset_acq_int(&m->busy_lock, &x, x + VPB_ONE_SHARER))
			return (true);
	}
}

static bool
xg_vm_trybusy(vm_page_t m, int allocflags)
{
	if ((allocflags & (VM_ALLOC_SBUSY | VM_ALLOC_IGN_SBUSY)) != 0)
		return (xg_vm_trysbusy(m));
	return (xg_vm_tryxbusy(m));
}

static void
xg_vm_sunbusy(vm_page_t m)
{
	u_int x = atomic_load_int(&m->busy_lock);

	for (;;) {
		if (VPB_SHARERS(x) > 1) {
			if (atomic_fcmpset_int(&m->busy_lock, &x, x - VPB_ONE_SHARER))
				return;
			continue;
		}
		if (atomic_fcmpset_rel_int(&m->busy_lock, &x, VPB_UNBUSIED)) {
			if ((x & VPB_BIT_WAITERS) != 0)
				xg_vm_wakeup(m);
			return;
		}
	}
}

static void
xg_vm_busy_release(vm_page_t m)
{
	if ((atomic_load_int(&m->busy_lock) & VPB_BIT_SHARED) != 0)
		xg_vm_sunbusy(m);
	else
		vm_page_xunbusy(m);
}

/* LinuxKPI trylock_page: i915 userptr put_pages takes it before set_page_dirty (N-270 hit the stub) */
int
vm_page_tryxbusy(vm_page_t m)
{
	return (xg_vm_tryxbusy(m));
}

void
vm_page_xunbusy_hard(vm_page_t m)
{
	atomic_store_rel_int(&m->busy_lock, VPB_UNBUSIED);
	xg_vm_wakeup(m);
}

static void
xg_vm_wire(vm_page_t m)
{
	atomic_add_int(&m->ref_count, 1);
}

/* _vm_page_busy_sleep: true when it slept (and dropped the object lock if locked) */
static bool
xg_vm_busy_sleep(vm_object_t obj, vm_page_t m, vm_pindex_t pindex, int allocflags, bool locked)
{
	bool xsleep = (allocflags & (VM_ALLOC_SBUSY | VM_ALLOC_IGN_SBUSY)) != 0;
	u_int x;

	if (atomic_load_int(&m->busy_lock) == VPB_UNBUSIED)
		return (false);
	sleepq_lock(m);
	x = atomic_load_int(&m->busy_lock);
	do {
		if (x == VPB_UNBUSIED || (xsleep && (x & VPB_BIT_SHARED) != 0) ||
		    m->object != obj || m->pindex != pindex) {
			sleepq_release(m);
			return (false);
		}
		if ((x & VPB_BIT_WAITERS) != 0)
			break;
	} while (!atomic_fcmpset_int(&m->busy_lock, &x, x | VPB_BIT_WAITERS));
	if (locked)
		VM_OBJECT_WUNLOCK(obj);
	sleepq_add(m, NULL, "vmpba", 0, 0);
	sleepq_wait(m, PVM);
	return (true);
}

bool
vm_page_busy_acquire(vm_page_t m, int allocflags)
{
	vm_object_t obj = atomic_load_ptr(&m->object);
	bool locked;

	for (;;) {
		if (xg_vm_trybusy(m, allocflags)) {
			if ((allocflags & VM_ALLOC_WIRED) != 0)
				xg_vm_wire(m);
			return (true);
		}
		if ((allocflags & VM_ALLOC_NOWAIT) != 0)
			return (false);
		/* VM_OBJECT_WOWNED without _rw_wowned, which the lock shim does not export */
		locked = obj != NULL && !(obj->lock.rw_lock & RW_LOCK_READ) &&
		    RW_OWNER(obj->lock.rw_lock) == (uintptr_t)curthread;
		if (xg_vm_busy_sleep(obj, m, m->pindex, allocflags, locked) && locked)
			VM_OBJECT_WLOCK(obj);
		if ((allocflags & VM_ALLOC_WAITFAIL) != 0)
			return (false);
	}
}

/* ---- page runs ---- */
static void
xg_vm_page_init(vm_page_t m, vm_paddr_t pa, vm_memattr_t ma)
{
	m->phys_addr = pa;
	m->a.queue = PQ_NONE;
	m->oflags = VPO_UNMANAGED;
	m->busy_lock = VPB_UNBUSIED;
	TAILQ_INIT(&m->md.pv_list);
	m->md.pat_mode = ma;
}

static struct xg_vm_run *
xg_vm_run_new(u_long npages, int kind)
{
	struct xg_vm_run *r;

	r = malloc(sizeof(*r) + npages * sizeof(struct vm_page), M_XGVM, M_NOWAIT | M_ZERO);
	if (r != NULL) {
		r->npages = npages;
		r->nlive = npages;
		r->kind = kind;
	}
	return (r);
}

/*
 * The kept mappings of [pa, pa + npages), out of both tables; the caller holds xg_vm_mtx and releases them after it. They
 * used to stay for good. A page of a process that the CPU had read once was then still mapped in the kernel after the
 * process gave it back, and XNU can take such a page for a contiguous block without a look at its mappings; it finds the
 * mapping when the block is freed ("pmap_recycle_page: page is referenced"). So they go before the page's wiring does.
 */
static struct xg_vm_pmap *
xg_vm_kept_take(vm_paddr_t pa, u_long npages)
{
	struct xg_vm_pmap *list = NULL, *p;

	while (xg_vm_kept_n != 0 && (p = XG_VM_PMAP_PCTRIE_LOOKUP_GE(&xg_vm_pmaps, pa)) != NULL && p->pa < pa + ptoa(npages)) {
		if (p->km != NULL)
			XG_VM_KMAP_PCTRIE_REMOVE(&xg_vm_kmaps, p->km->kva);
		XG_VM_PMAP_PCTRIE_REMOVE(&xg_vm_pmaps, p->pa);
		xg_vm_kept_n--;
		xg_vm_kept_back++;
		p->next = list;
		list = p;
	}
	return (list);
}

static void
xg_vm_kept_release(struct xg_vm_pmap *p)
{
	struct xg_vm_pmap *next;

	for (; p != NULL; p = next) {
		next = p->next;
		xg_vm_x_release(p->xm);
		free(p->km, M_XGVM);
		free(p, M_XGVM);
	}
}

/* into the table, with xg_vm_mtx held; the caller releases what is added to *kept after it */
static int
xg_vm_run_enter(struct xg_vm_run *r, struct xg_vm_pmap **kept)
{
	struct xg_vm_run *prev = XG_VM_RUN_PCTRIE_LOOKUP_LE(&xg_vm_runs, r->pa + ptoa(r->npages) - 1);
	struct xg_vm_pmap *p, *next;
	int error;

	if (prev != NULL && prev->pa + ptoa(prev->npages) > r->pa)
		return (EBUSY);
	if ((error = XG_VM_RUN_PCTRIE_INSERT(&xg_vm_runs, r)) != 0 || r->kva == NULL)
		return (error);
	/* memory IOKit just gave this run: a mapping kept from the page's earlier life has no user any more */
	for (p = xg_vm_kept_take(r->pa, r->npages); p != NULL; p = next) {
		next = p->next;
		p->next = *kept;
		*kept = p;
		xg_vm_kept_over++;
	}
	return (0);
}

static int
xg_vm_run_insert(struct xg_vm_run *r)
{
	struct xg_vm_pmap *kept = NULL;
	int error;

	mtx_lock(&xg_vm_mtx);
	error = xg_vm_run_enter(r, &kept);
	mtx_unlock(&xg_vm_mtx);
	xg_vm_kept_release(kept);
	return (error);
}

static struct xg_vm_run *
xg_vm_run_find(vm_paddr_t pa)
{
	struct xg_vm_run *r;

	xg_vm_init();
	mtx_lock(&xg_vm_mtx);
	r = XG_VM_RUN_PCTRIE_LOOKUP_LE(&xg_vm_runs, pa);
	if (r != NULL && pa >= r->pa + ptoa(r->npages))
		r = NULL;
	mtx_unlock(&xg_vm_mtx);
	return (r);
}

static void
xg_vm_hold_put(struct xg_vm_hold *h)
{
	if (h != NULL && atomic_fetchadd_int(&h->refs, -1) == 1) {
		xg_vm_x_release(h->xm);
		free(h, M_XGVM);
	}
}

#include "xg_hold.h"
#include "xg_loose.h"

/*
 * The user page at pa with a new wiring, NULL when there is none. A one-page run whose last wiring is gone is being
 * freed (vm_page_unwire drops the count before vm_page_free removes the run), so it must not be wired again: *dying
 * says to wait for it to leave the table.
 */
static vm_page_t
xg_vm_run_wire_user(vm_paddr_t pa, bool *dying, int *other)
{
	struct xg_vm_run *r;
	vm_page_t m = NULL;

	*dying = false;
	*other = 0;
	mtx_lock(&xg_vm_mtx);
	r = XG_VM_RUN_PCTRIE_LOOKUP_LE(&xg_vm_runs, pa);
	if (r != NULL && pa < r->pa + ptoa(r->npages)) {
		if (r->kind != XG_RUN_USER)
			*other = r->kind;	/* not user memory: the caller refuses it */
		else {
			m = &r->pages[atop(pa - r->pa)];
			if (!xg_vm_user_rewire(r, m)) {
				*dying = true;
				m = NULL;
			}
		}
	}
	mtx_unlock(&xg_vm_mtx);
	return (m);
}

static bool xg_vm_pool_put(struct xg_vm_run *r);
#include "xg_vmtrace.h"

static void
xg_vm_run_destroy_now(struct xg_vm_run *r)
{
	struct xg_vm_pmap *kept = NULL;
	struct xg_vm_kmap *k;

	if (r->kind == XG_RUN_PAGES && (k = xg_vm_kmap_take((vm_offset_t)r->kva, XG_KM_PAGES)) != NULL)
		free(k, M_XGVM);
	mtx_lock(&xg_vm_mtx);
	if (xg_vm_run_loose(r))
		xg_vm_loose_remove(r, r->npages);
	else
		XG_VM_RUN_PCTRIE_REMOVE(&xg_vm_runs, r->pa);
	if (r->kind == XG_RUN_USER)
		kept = xg_vm_kept_take(r->pa, r->npages);
	mtx_unlock(&xg_vm_mtx);
	xg_vm_kept_release(kept);
	if (r->kind == XG_RUN_USER) {
		xg_vm_hold_put(r->hold);
		free(r, M_XGVM);
		return;
	}
	if (r->kind != XG_RUN_FICT)
		atomic_subtract_long(&xg_vm_npages, r->npages);
	if (xg_tr_put(r))
		return;
	unsigned long long xt = xg_pgstat_now();
	xg_vm_x_release(r->xm);
	xg_pgstat_add(XG_PG_RUN_FREE, xt, r->npages);
	free(r, M_XGVM);
}

/* a run whose last page is gone: kept by the zeroed chunk pool, or released */
static void
xg_vm_run_destroy(struct xg_vm_run *r)
{
	if (!xg_vm_pool_put(r))
		xg_vm_run_destroy_now(r);
}

/* physmask for IOBufferMemoryDescriptor: the address bits allowed under high, low bits cleared for alignment */
static uint64_t
xg_vm_physmask(vm_paddr_t high, u_long alignment)
{
	uint64_t mask;

	/* the largest 2^n - 1 not above high; the exact limit is checked after the allocation */
	if (high == ~(vm_paddr_t)0 || ((high + 1) & high) == 0)
		mask = high;
	else
		mask = (1ull << (flsll(high + 1) - 1)) - 1;
	if (alignment > PAGE_SIZE)
		mask &= ~((uint64_t)alignment - 1);
	return (mask & ~(uint64_t)PAGE_MASK);
}

/* one contiguous IOKit allocation, checked against FreeBSD's low/high/boundary limits */
static struct xg_vm_run *
xg_vm_run_alloc(u_long npages, vm_paddr_t low, vm_paddr_t high, u_long alignment, vm_paddr_t boundary,
    vm_memattr_t ma, int kind, void **kvap)
{
	struct xg_vm_run *r;
	struct xg_vm_kmap *pk = NULL;
	unsigned long long pa;
	void *kva;
	vm_size_t size = ptoa(npages);
	u_long i;

	xg_vm_init();
	if (npages == 0 || (alignment & (alignment - 1)) != 0 || (boundary & (boundary - 1)) != 0)
		return (NULL);
	if ((r = xg_vm_run_new(npages, kind)) == NULL)
		return (NULL);
	r->xm = xg_vm_x_alloc(size, xg_vm_physmask(high, alignment), kind == XG_RUN_KMEM ? xg_vm_cache(ma) :
	    XG_VM_CACHE_DEFAULT, &kva, &pa);
	if (r->xm == NULL)
		goto fail;
	if (pa < low || pa + size - 1 > high || (alignment > 1 && (pa & (alignment - 1)) != 0) ||
	    (boundary != 0 && (pa & ~(boundary - 1)) != ((pa + size - 1) & ~(boundary - 1)))) {
		printf("xegfx: vm: %lu pages at 0x%llx miss [0x%lx, 0x%lx] align 0x%lx boundary 0x%lx\n", npages,
		    pa, (u_long)low, (u_long)high, alignment, (u_long)boundary);
		goto fail;
	}
	r->pa = pa;
	r->kva = kva;
	/* page runs take their attribute after zeroing (pmap_page_set_memattr), kmem runs are mapped with it */
	for (i = 0; i < npages; i++)
		xg_vm_page_init(&r->pages[i], pa + ptoa(i), kind == XG_RUN_KMEM ? ma : VM_MEMATTR_DEFAULT);
	if (kind == XG_RUN_PAGES) {
		/* the run's mapping, so DMAP_TO_PHYS and VIRT_IN_DMAP find its pages' addresses */
		if ((pk = malloc(sizeof(*pk), M_XGVM, M_NOWAIT | M_ZERO)) == NULL)
			goto fail;
		pk->kva = (uint64_t)kva;
		pk->size = size;
		pk->kind = XG_KM_PAGES;
		pk->pa = pa;
		pk->run = r;
	}
	if (xg_vm_run_insert(r) != 0)
		goto fail;
	if (pk != NULL && xg_vm_kmap_insert(pk) != 0) {
		mtx_lock(&xg_vm_mtx);
		XG_VM_RUN_PCTRIE_REMOVE(&xg_vm_runs, r->pa);
		mtx_unlock(&xg_vm_mtx);
		goto fail;
	}
	atomic_add_long(&xg_vm_npages, npages);
	if (kvap != NULL)
		*kvap = kva;
	return (r);
fail:
	free(pk, M_XGVM);
	xg_vm_x_release(r->xm);
	free(r, M_XGVM);
	return (NULL);
}

static void
xg_vm_page_release(vm_page_t m)
{
	struct xg_vm_run *r = xg_vm_run_whole(xg_vm_run_find(m->phys_addr));

	if (r == NULL)
		panic("xegfx: vm: free of page %p (pa 0x%lx) the shim does not own", m, (u_long)m->phys_addr);
	if (r->kind == XG_RUN_FICT)
		return;
	if (atomic_fetchadd_long(&r->nlive, -1) == 1)
		xg_vm_run_destroy(r);
}

static void
xg_vm_zero(vm_page_t m)
{
	memset(PHYS_TO_DMAP(VM_PAGE_TO_PHYS(m)), 0, PAGE_SIZE);
}

vm_page_t
PHYS_TO_VM_PAGE(vm_paddr_t pa)
{
	struct xg_vm_run *r = xg_vm_run_find(pa);

	return (r == NULL ? NULL : xg_vm_run_page(r, pa));
}

vm_page_t
vm_page_alloc_noobj_contig_domain(int domain, int req, u_long npages, vm_paddr_t low, vm_paddr_t high,
    u_long alignment, vm_paddr_t boundary, vm_memattr_t memattr)
{
	struct xg_vm_run *r;
	u_long i;

	for (;;) {
		r = xg_vm_run_alloc(npages, low, high, MAX(alignment, PAGE_SIZE), boundary, memattr, XG_RUN_PAGES,
		    NULL);
		if (r != NULL)
			break;
		if ((req & (VM_ALLOC_WAITOK | VM_ALLOC_WAITFAIL)) == 0)
			return (NULL);
		vm_wait(NULL);
		if ((req & VM_ALLOC_WAITFAIL) != 0)
			return (NULL);
	}
	for (i = 0; i < npages; i++) {
		vm_page_t m = &r->pages[i];

		if ((req & VM_ALLOC_WIRED) != 0)
			m->ref_count = 1;
		if ((req & VM_ALLOC_NOFREE) != 0)
			m->flags |= PG_NOFREE;
		if ((req & VM_ALLOC_ZERO) != 0) {
			xg_vm_zero(m);
			m->flags |= PG_ZERO;
		}
		if (memattr != VM_MEMATTR_DEFAULT)
			pmap_page_set_memattr(m, memattr);
	}
	return (&r->pages[0]);
}

vm_page_t
vm_page_alloc_noobj_contig(int req, u_long npages, vm_paddr_t low, vm_paddr_t high, u_long alignment,
    vm_paddr_t boundary, vm_memattr_t memattr)
{
	return (vm_page_alloc_noobj_contig_domain(0, req, npages, low, high, alignment, boundary, memattr));
}

vm_page_t
vm_page_alloc_noobj(int req)
{
	return (vm_page_alloc_noobj_contig_domain(0, req, 1, 0, ~(vm_paddr_t)0, PAGE_SIZE, 0,
	    VM_MEMATTR_DEFAULT));
}

/* nothing the shim could evict to make a contiguous run: report a shortage so callers vm_wait and retry */
int
vm_page_reclaim_contig(int req, u_long npages, vm_paddr_t low, vm_paddr_t high, u_long alignment,
    vm_paddr_t boundary)
{
	return (ENOMEM);
}

/* XNU frees memory on its own schedule; give it a tick */
void
vm_wait(vm_object_t obj)
{
	pause("vmwait", hz / 100 + 1);
}

/* XNU's free count is not in the KPI: report what the shim does not hold of half of RAM */
u_int
vm_free_count(void)
{
	long half = physmem / 2, held = (long)xg_vm_npages;

	return (held >= half ? 0 : (u_int)MIN(half - held, UINT_MAX));
}

void
swap_pager_status(int *total, int *used)
{
	*total = 0;
	*used = 0;
}

/* ---- fictitious pages ---- */
void
vm_page_initfake(vm_page_t m, vm_paddr_t paddr, vm_memattr_t memattr)
{
	if ((m->flags & PG_FICTITIOUS) == 0) {
		m->phys_addr = paddr;
		m->a.queue = PQ_NONE;
		m->flags = PG_FICTITIOUS;
		m->oflags = VPO_UNMANAGED;
		m->busy_lock = VPB_CURTHREAD_EXCLUSIVE;
		m->ref_count = 1;
		TAILQ_INIT(&m->md.pv_list);
	}
	pmap_page_set_memattr(m, memattr);
}

vm_page_t
vm_page_getfake(vm_paddr_t paddr, vm_memattr_t memattr)
{
	vm_page_t m = malloc(sizeof(*m), M_XGVM, M_WAITOK | M_ZERO);

	vm_page_initfake(m, paddr, memattr);
	return (m);
}

void
vm_page_updatefake(vm_page_t m, vm_paddr_t paddr, vm_memattr_t memattr)
{
	m->phys_addr = paddr;
	pmap_page_set_memattr(m, memattr);
}

void
vm_page_putfake(vm_page_t m)
{
	if (m->object != NULL)
		atomic_swap_int(&m->busy_lock, VPB_FREED);
	free(m, M_XGVM);
}

int
vm_phys_fictitious_reg_range(vm_paddr_t start, vm_paddr_t end, vm_memattr_t memattr)
{
	struct xg_vm_run *r;
	u_long i, n;

	xg_vm_init();
	if (start >= end || (start & PAGE_MASK) != 0)
		return (EINVAL);
	n = atop(end - start);
	r = malloc(sizeof(*r) + n * sizeof(struct vm_page), M_XGVM, M_WAITOK | M_ZERO);
	r->pa = start;
	r->npages = n;
	r->nlive = n;
	r->kind = XG_RUN_FICT;
	for (i = 0; i < n; i++) {
		vm_page_initfake(&r->pages[i], start + ptoa(i), memattr);
		r->pages[i].oflags &= ~VPO_UNMANAGED;
		r->pages[i].busy_lock = VPB_UNBUSIED;
	}
	if (xg_vm_run_insert(r) != 0) {
		free(r, M_XGVM);
		return (EBUSY);
	}
	return (0);
}

void
vm_phys_fictitious_unreg_range(vm_paddr_t start, vm_paddr_t end)
{
	struct xg_vm_run *r = xg_vm_run_find(start);

	if (r == NULL || r->kind != XG_RUN_FICT || r->pa != start || r->pa + ptoa(r->npages) != end) {
		printf("xegfx: vm: unregister of unknown fictitious range 0x%lx-0x%lx\n", (u_long)start, (u_long)end);
		return;
	}
	xg_vm_run_destroy(r);
}

/* ---- page state ---- */
void
vm_page_dirty_KBI(vm_page_t m)
{
	m->dirty = VM_PAGE_BITS_ALL;
}

void
vm_page_reference(vm_page_t m)
{
	vm_page_aflag_set(m, PGA_REFERENCED);
}

void
vm_page_valid(vm_page_t m)
{
	if (vm_page_xbusied(m))
		m->valid = VM_PAGE_BITS_ALL;
	else
		atomic_set_8((volatile uint8_t *)&m->valid, VM_PAGE_BITS_ALL);
}

/* ---- pages in objects ---- */
static void
xg_vm_insert_done(vm_page_t m, vm_object_t object)
{
	object->resident_page_count++;
	if ((object->flags & OBJ_UNMANAGED) == 0 && (m->flags & PG_FICTITIOUS) == 0)
		m->oflags &= ~VPO_UNMANAGED;
}

static void
xg_vm_remove_done(vm_page_t m)
{
	m->object->resident_page_count--;
	m->object = NULL;
}

int
vm_page_iter_insert(vm_page_t m, vm_object_t object, vm_pindex_t pindex, struct pctrie_iter *pages)
{
	m->object = object;
	m->pindex = pindex;
	m->ref_count |= VPRC_OBJREF;
	if (vm_radix_iter_insert(pages, m) != 0) {
		m->object = NULL;
		m->pindex = 0;
		m->ref_count &= ~VPRC_OBJREF;
		return (1);
	}
	xg_vm_insert_done(m, object);
	return (0);
}

static int
xg_vm_insert(vm_page_t m, vm_object_t object, vm_pindex_t pindex)
{
	m->object = object;
	m->pindex = pindex;
	m->ref_count |= VPRC_OBJREF;
	if (vm_radix_insert(&object->rtree, m) != 0) {
		m->object = NULL;
		m->pindex = 0;
		m->ref_count &= ~VPRC_OBJREF;
		return (1);
	}
	xg_vm_insert_done(m, object);
	return (0);
}

/* the caller holds the page xbusy; true when the object's reference was the page's last */
static bool
xg_vm_remove_xbusy(vm_page_t m)
{
	vm_radix_remove(&m->object->rtree, m->pindex);
	xg_vm_remove_done(m);
	return (vm_page_drop(m, VPRC_OBJREF) == VPRC_OBJREF);
}

bool
vm_page_remove(vm_page_t m)
{
	bool dropped = xg_vm_remove_xbusy(m);

	vm_page_xunbusy(m);
	return (dropped);
}

bool
vm_page_iter_remove(struct pctrie_iter *pages, vm_page_t m)
{
	bool dropped;

	vm_radix_iter_remove(pages);
	xg_vm_remove_done(m);
	dropped = vm_page_drop(m, VPRC_OBJREF) == VPRC_OBJREF;
	vm_page_xunbusy(m);
	return (dropped);
}

void
vm_page_replace(vm_page_t mnew, vm_object_t object, vm_pindex_t pindex, vm_page_t mold)
{
	bool dropped;

	mnew->object = object;
	mnew->pindex = pindex;
	atomic_set_int(&mnew->ref_count, VPRC_OBJREF);
	if (vm_radix_replace(&object->rtree, mnew) != mold)
		panic("xegfx: vm: vm_page_replace: %p was not at index %lu", mold, (u_long)pindex);
	mold->object = NULL;
	dropped = vm_page_drop(mold, VPRC_OBJREF) == VPRC_OBJREF;
	vm_page_xunbusy(mold);
	if (dropped)
		vm_page_free(mold);
}

/* vm_page_free up to the memory itself, which is the caller's to give back; false: a page that is never freed */
static bool
xg_vm_page_clear(vm_page_t m)
{
	m->flags &= ~PG_ZERO;
	if (m->object != NULL) {
		VM_OBJECT_ASSERT_WLOCKED(m->object);
		vm_radix_remove(&m->object->rtree, m->pindex);
		xg_vm_remove_done(m);
		m->ref_count &= ~VPRC_OBJREF;
	}
	/* fictitious pages are never freed (vm_page_free_prep) */
	if ((m->flags & PG_FICTITIOUS) != 0) {
		if (m->busy_lock != VPB_UNBUSIED)
			vm_page_xunbusy(m);
		return (false);
	}
	if (VPRC_WIRE_COUNT(m->ref_count) != 0)
		panic("xegfx: vm: freeing wired page %p (ref 0x%x)", m, m->ref_count);
	if ((m->flags & PG_NOFREE) != 0)
		panic("xegfx: vm: freeing NOFREE page %p", m);
	if ((atomic_swap_int(&m->busy_lock, VPB_FREED) & VPB_BIT_WAITERS) != 0)
		xg_vm_wakeup(m);
	m->a.flags = 0;
	m->valid = 0;
	m->dirty = 0;
	return (true);
}

void
vm_page_free(vm_page_t m)
{
	if (xg_vm_page_clear(m))
		xg_vm_page_release(m);
}

bool
vm_page_unwire_noq(vm_page_t m)
{
	u_int old;

	if (xg_vm_page_is_userblk(m)) {
		xg_vm_user_unwire(m);	/* frees what has to go; the caller must not */
		return (false);
	}
	old = vm_page_drop(m, 1);

	if (VPRC_WIRE_COUNT(old) == 0)
		panic("xegfx: vm: unwire of unwired page %p", m);
	return (VPRC_WIRE_COUNT(old) == 1);
}

/* no page queues: the last wiring of an object page leaves it in the object, the last reference frees it */
void
vm_page_unwire(vm_page_t m, uint8_t queue)
{
	u_int old;

	if (xg_vm_page_is_userblk(m)) {
		xg_vm_user_unwire(m);
		return;
	}
	old = vm_page_drop(m, 1);

	if (VPRC_WIRE_COUNT(old) == 0)
		panic("xegfx: vm: unwire of unwired page %p", m);
	if ((old & ~VPRC_BLOCKED) == 1)
		vm_page_free(m);
}

/*
 * Zeroed chunk pool (debug.xegfx_vm_pool = cap in MB; 0 = off, the default). Takes the rest of the page work out of
 * the frame: a freed object's chunk runs (all pages gone, so neither the GPU nor any object can still reach them)
 * stay allocated in the pool instead of going back to IOKit, and a pool thread zeroes them; it also keeps at least
 * half the cap allocated and zeroed ahead. xg_vm_alloc_chunk then takes a run that is already allocated, mapped,
 * in the run table and zeroed. Only runs of the current chunk size, and only for objects with the default memory
 * attribute; a changed chunk size or kind or a lower cap drains the pool on the thread.
 */
static struct mtx xg_pool_mtx;
static struct xg_vm_run *xg_pool_clean, *xg_pool_dirty;	/* zeroed / to zero */
static u_long xg_pool_nclean, xg_pool_ndirty;
static int xg_pool_mb, xg_pool_c;
static bool xg_pool_loose;	/* the kind of its chunks (xg_loose.h) */
static struct taskqueue *xg_pool_tq;
static struct task xg_pool_task;
static volatile u_int xg_pool_state;	/* 0 off, 1 starting, 2 up */

static u_long
xg_pool_cap_runs(void)
{
	return (xg_pool_c < 2 ? 0 : ((u_long)xg_pool_mb << 20) / ptoa(xg_pool_c));
}

static bool
xg_vm_pool_put(struct xg_vm_run *r)
{
	bool kept = false;

	if (atomic_load_acq_int(&xg_pool_state) != 2 || r->kind != XG_RUN_PAGES || r->npages < 2)
		return (false);
	mtx_lock(&xg_pool_mtx);
	if (xg_pool_mb > 0 && r->npages == (u_long)xg_pool_c && xg_vm_run_loose(r) == xg_pool_loose && xg_pool_nclean + xg_pool_ndirty <
	    xg_pool_cap_runs()) {
		r->pnext = xg_pool_dirty;
		xg_pool_dirty = r;
		xg_pool_ndirty++;
		kept = true;
	}
	mtx_unlock(&xg_pool_mtx);
	if (kept)
		taskqueue_enqueue(xg_pool_tq, &xg_pool_task);
	return (kept);
}

/* a zeroed run of c pages with fresh page structures (PG_ZERO, unbusied, unwired, no object), or NULL */
static vm_page_t
xg_vm_pool_take(int c, vm_memattr_t ma)
{
	struct xg_vm_run *r = NULL;
	unsigned long long xt;
	bool low = false, dirty = false;
	u_long i;

	if (atomic_load_acq_int(&xg_pool_state) != 2 || ma != VM_MEMATTR_DEFAULT)
		return (NULL);
	xt = xg_pgstat_now();
	mtx_lock(&xg_pool_mtx);
	if (xg_pool_mb > 0 && c == xg_pool_c && xg_pool_loose == (atomic_load_int(&xg_vm_loose) != 0)) {
		if ((r = xg_pool_clean) != NULL) {
			xg_pool_clean = r->pnext;
			xg_pool_nclean--;
		} else if (xg_pool_loose && (r = xg_pool_dirty) != NULL) {
			xg_pool_dirty = r->pnext;	/* 6 us to zero it here; 16 single pages cost about 190 */
			xg_pool_ndirty--;
			dirty = true;
		}
		low = xg_pool_nclean < xg_vm_pool_low(xg_pool_cap_runs(), atomic_load_int(&xg_vm_guard));
	}
	mtx_unlock(&xg_pool_mtx);
	if (low)
		taskqueue_enqueue(xg_pool_tq, &xg_pool_task);
	if (r == NULL)
		return (NULL);
	r->pnext = NULL;
	if (dirty) {
		memset(r->kva, 0, ptoa(r->npages));
		xg_pgstat_add(XG_PG_POOL_DIRTY, xt, r->npages);
	}
	for (i = 0; i < r->npages; i++) {
		vm_page_t m = &r->pages[i];
		vm_paddr_t pa = m->phys_addr;

		memset(m, 0, sizeof(*m));
		xg_vm_page_init(m, pa, VM_MEMATTR_DEFAULT);
		m->flags = PG_ZERO;
	}
	atomic_store_rel_long(&r->nlive, r->npages);
	xg_pgstat_add(XG_PG_POOL_TAKE, xt, r->npages);
	return (&r->pages[0]);
}

/* c pages in one allocation for a chunk: aligned to its size and next to each other in memory, or loose */
static struct xg_vm_run *
xg_vm_chunk_run(int c, bool loose)
{
	return (loose ? xg_vm_loose_alloc((u_long)c) : xg_vm_run_alloc((u_long)c, 0, ~(vm_paddr_t)0, ptoa(c), 0,
	    VM_MEMATTR_DEFAULT, XG_RUN_PAGES, NULL));
}

/* a new loose chunk as xg_vm_pool_take gives one, or NULL */
static vm_page_t
xg_vm_loose_pages(int c, vm_memattr_t ma)
{
	struct xg_vm_run *r;

	if (ma != VM_MEMATTR_DEFAULT || (r = xg_vm_chunk_run(c, true)) == NULL)
		return (NULL);
	memset(r->kva, 0, ptoa(r->npages));
	for (u_long i = 0; i < r->npages; i++)
		r->pages[i].flags = PG_ZERO;
	return (&r->pages[0]);
}

static void
xg_vm_pool_work(void *arg __unused, int pending __unused)
{
	for (;;) {
		const bool loose = atomic_load_int(&xg_vm_loose) != 0;
		bool other;
		struct xg_vm_run *r = NULL, *drop = NULL;
		int c = atomic_load_int(&xg_vm_chunk), make = 0;
		unsigned long long xt;

		mtx_lock(&xg_pool_mtx);
		other = c != xg_pool_c || loose != xg_pool_loose;
		if (other || c < 2 || xg_pool_nclean + xg_pool_ndirty > xg_pool_cap_runs()) {
			/* other chunk size or kind, chunks off or over the cap: drop runs until it fits */
			if ((drop = xg_pool_clean) != NULL) {
				xg_pool_clean = drop->pnext;
				xg_pool_nclean--;
			} else if ((drop = xg_pool_dirty) != NULL) {
				xg_pool_dirty = drop->pnext;
				xg_pool_ndirty--;
			} else if (other) {
				xg_pool_c = c;	/* empty: adopt the new size and kind and look again */
				xg_pool_loose = loose;
				make = -1;
			}
		} else if ((r = xg_pool_dirty) != NULL) {
			xg_pool_dirty = r->pnext;
			xg_pool_ndirty--;
		} else if (xg_pool_mb > 0 && xg_pool_nclean <
		    xg_vm_pool_low(xg_pool_cap_runs(), atomic_load_int(&xg_vm_guard)))
			make = c;
		mtx_unlock(&xg_pool_mtx);
		if (drop != NULL) {
			xg_vm_run_destroy_now(drop);
			continue;
		}
		if (make < 0)
			continue;
		xt = xg_pgstat_now();
		if (r != NULL) {
			memset(r->kva, 0, ptoa(r->npages));
			xg_pgstat_add(XG_PG_POOL_ZERO, xt, r->npages);
		} else if (make > 0) {
			if ((r = xg_vm_chunk_run(make, loose)) == NULL)
				return;	/* IOKit is short: try again at the next take */
			memset(r->kva, 0, ptoa(r->npages));
			xg_pgstat_add(XG_PG_POOL_NEW, xt, r->npages);
		} else
			return;
		mtx_lock(&xg_pool_mtx);
		r->pnext = xg_pool_clean;
		xg_pool_clean = r;
		xg_pool_nclean++;	/* a size change meanwhile is dropped by the next pass */
		mtx_unlock(&xg_pool_mtx);
	}
}

int
xg_vm_pool_set(int mb)
{
	if (mb < 0 || mb > 2048)
		return (EINVAL);
	xg_vm_init();
	if (atomic_cmpset_int(&xg_pool_state, 0, 1)) {
		mtx_init(&xg_pool_mtx, "xgvmpool", NULL, MTX_DEF);
		TASK_INIT(&xg_pool_task, 0, xg_vm_pool_work, NULL);
		xg_pool_tq = taskqueue_create("xgvm pool", M_WAITOK, taskqueue_thread_enqueue, &xg_pool_tq);
		if (xg_pool_tq == NULL || taskqueue_start_threads(&xg_pool_tq, 1, PWAIT, "xgvm pool") != 0) {
			atomic_store_rel_int(&xg_pool_state, 0);	/* a thread that failed leaves its queue; harmless */
			return (ENOMEM);
		}
		atomic_store_rel_int(&xg_pool_state, 2);
	}
	while (atomic_load_acq_int(&xg_pool_state) == 1)
		pause("xgvmpool", 1);
	if (atomic_load_acq_int(&xg_pool_state) != 2)
		return (ENOMEM);
	mtx_lock(&xg_pool_mtx);
	xg_pool_mb = mb;
	mtx_unlock(&xg_pool_mtx);
	taskqueue_enqueue(xg_pool_tq, &xg_pool_task);
	return (0);
}

int
xg_vm_loose_set(int on)
{
	if (on != 0 && on != 1)
		return (EINVAL);
	atomic_store_rel_int(&xg_vm_loose, on);
	if (atomic_load_acq_int(&xg_pool_state) == 2)
		taskqueue_enqueue(xg_pool_tq, &xg_pool_task);	/* the thread changes the pool's chunks for the other kind */
	return (0);
}

/* what the pool's size comes from: the boot size (0 = chunks off or not started), the desktop, or a size set by hand (+ 1) */
static volatile int xg_pool_base, xg_pool_desk, xg_pool_byhand;

static int
xg_vm_pool_want(void)
{
	int hand = atomic_load_int(&xg_pool_byhand), base = atomic_load_int(&xg_pool_base), desk = atomic_load_int(&xg_pool_desk);

	return (hand != 0 ? hand - 1 : base == 0 ? -1 : desk > base ? desk : base);
}

/* The boot, the display and a sysctl may all get here at the same time: whoever sets a size looks again afterwards, so an
 * older one never stays. */
static int
xg_vm_pool_follow(void)
{
	int want, err;

	atomic_thread_fence_seq_cst();
	while ((want = xg_vm_pool_want()) >= 0) {
		if ((err = xg_vm_pool_set(want)) != 0)
			return (err);
		atomic_thread_fence_seq_cst();
		if (want == xg_vm_pool_want())
			break;
	}
	return (0);
}

void
xg_vm_pool_desktop(unsigned int w, unsigned int h)
{
	atomic_store_int(&xg_pool_desk, xg_vm_pool_desk_mb(w, h, xg_vm_x_memsize()));
	(void)xg_vm_pool_follow();
}

int
xg_vm_pool_hand(int mb)
{
	if (mb < -1 || mb > 2048)
		return (EINVAL);
	atomic_store_int(&xg_pool_byhand, mb + 1);
	return (xg_vm_pool_follow());
}

/* A/B in 0.1.3: chunk 16 + pool 64 MB cut the shmem page cost 10x during window animations */
/* The chunks stay off with more than 48 GB of memory, until the cause is known: a laptop with 64 GB panicked in unrelated
 * parts of macOS, mostly with kernel data found zeroed, and was stable with -xegfxnochunk and with maxmem=49152 (issue 32).
 * -xegfxchunk turns them on there. -xegfxvmloose too, but as loose chunks (xg_loose.h), which ask for no contiguous memory. */
#define	XG_VM_CHUNK_TOP	(48ull << 30)
static bool
xg_vm_chunk_off(void)
{
	if (xg_vm_x_boot_flag("-xegfxnochunk")) {
		printf("xegfx: vm: -xegfxnochunk: one IOKit allocation per object page, no pool\n");
		return (true);
	}
	if (xg_vm_x_boot_flag("-xegfxvmloose")) {
		(void)xg_vm_loose_set(1);
		printf("xegfx: vm: -xegfxvmloose: the pages of a chunk come from anywhere in memory\n");
		return (false);
	}
	if (xg_vm_x_memsize() <= XG_VM_CHUNK_TOP || xg_vm_x_boot_flag("-xegfxchunk"))
		return (false);
	printf("xegfx: vm: more than 48 GB of memory: one IOKit allocation per object page, no pool (-xegfxchunk: as with less)\n");
	return (true);
}

void
xg_vm_defaults(void)
{
	const bool off = xg_vm_chunk_off();
	const int mb = 64;

	if (xg_vm_x_boot_flag("-xegfxvmtrace"))
		(void)xg_vm_trace_set(1);

	/* on since 0.3.1; not without the chunks, which is the plainest way. Each can be turned off while running (debug.xegfx_vm_*) */
	atomic_store_rel_int(&xg_vm_stretch, !off);
	(void)xg_vm_kpages_set(off ? 0 : 256);
	if (off)
		return;
	atomic_store_rel_int(&xg_vm_chunk, 16);
	atomic_store_rel_int(&xg_vm_guard, 1);
	printf("xegfx: vm: no contiguous search in the frame, pool %d MB\n", mb);
	atomic_store_int(&xg_pool_base, mb);
	if (xg_vm_pool_follow() != 0)
		printf("xegfx: vm: page chunk pool did not start\n");
}

void
xg_vm_pool_info(int *mb, unsigned long *clean, unsigned long *dirty)
{
	*mb = xg_pool_mb;
	*clean = xg_pool_nclean * (u_long)xg_pool_c;
	*dirty = xg_pool_ndirty * (u_long)xg_pool_c;
}

/*
 * Object page chunks (debug.xegfx_vm_chunk = c pages, a power of two; 0 or 1 = off). One page per IOKit allocation
 * costs ~3-7 us a page (IOBufferMemoryDescriptor, kernel mapping, run and kmap inserts), paid inside the first execbuf
 * that uses a new GEM object (v_pages): a window animation creating 16 MB surfaces paid tens of ms per frame. When the
 * page at a c-aligned index of a swap (shmem) object is missing, and the whole aligned block lies inside the object
 * and is empty, one contiguous c-page run (aligned to its size, so the GPU may use 64K pages) is allocated and zeroed
 * at once: its first page goes to the caller, the others enter the object valid and unbusied, as if grabbed and
 * released. Each page is still freed on its own (the run goes when its last page does). Returns the first page (*np
 * pages in the run), or NULL to fall back to a single page; xg_vm_chunk_fill enters the others once the first is in.
 * With debug.xegfx_vm_loose the pages are not contiguous; nothing is searched for then, so an empty pool does not mean
 * single pages: the caller makes the chunk itself.
 */
static vm_page_t
xg_vm_alloc_chunk(vm_object_t object, vm_pindex_t pindex, int req, u_long *np)
{
	int c = atomic_load_int(&xg_vm_chunk);
	unsigned long long xt;
	vm_page_t m, n;

	if (c < 2 || c > 512 || (c & (c - 1)) != 0 || object->type != OBJT_SWAP || (pindex & (c - 1)) != 0 ||
	    pindex + c > object->size || (req & VM_ALLOC_NOFREE) != 0)
		return (NULL);
	n = vm_radix_lookup_ge(&object->rtree, pindex);
	if (n != NULL && n->pindex < pindex + c)
		return (NULL);
	if ((m = xg_vm_pool_take(c, object->memattr)) == NULL) {
		/* the pool thread was woken by the take above; the caller goes on with single pages */
		if (atomic_load_int(&xg_vm_loose) != 0) {
			xt = xg_pgstat_now();
			m = xg_vm_loose_pages(c, object->memattr);
			xg_pgstat_add(XG_PG_CHUNK_DIRECT, xt, m == NULL ? 0 : (u_long)c);
		} else if (atomic_load_int(&xg_vm_guard) == 0 || atomic_load_acq_int(&xg_pool_state) != 2 || xg_pool_mb <= 0) {
			xt = xg_pgstat_now();
			m = vm_page_alloc_noobj_contig_domain(0, VM_ALLOC_ZERO, (u_long)c, 0, ~(vm_paddr_t)0, ptoa(c), 0,
			    object->memattr);
			xg_pgstat_add(XG_PG_CHUNK_DIRECT, xt, m == NULL ? 0 : (u_long)c);
		}
	}
	if (m == NULL)
		return (NULL);
	*np = (u_long)c;
	return (m);
}

/*
 * The chunk's pages after its first, which is already in the object at pindex (object write locked throughout). Returns how many of np are in.
 * An insert fails when the tree needs a node and there is no memory for it: the indexes are empty. The pages from there on go back to the run,
 * and their indexes get single pages later, from a caller that can wait. This used to panic (a Mac short of memory, not a bug).
 */
static u_long
xg_vm_chunk_fill(vm_object_t object, vm_page_t m, vm_pindex_t pindex, u_long np)
{
	for (u_long i = 1; i < np; i++) {
		vm_page_t n = m + i;

		n->valid = VM_PAGE_BITS_ALL;	/* zeroed (PG_ZERO) at allocation */
		if (xg_vm_insert(n, object, pindex + i) != 0) {
			n->valid = 0;
			for (u_long k = i; k < np; k++)
				xg_vm_page_release(m + k);	/* never entered the object */
			return (i);
		}
	}
	return (np);
}

/* no memory for the page or for its node in the tree: WAITFAIL drops the lock and waits, and the caller looks the page up again */
static void
xg_vm_alloc_wait(vm_object_t object, int req, struct pctrie_iter *pages)
{
	if ((req & VM_ALLOC_WAITFAIL) == 0)
		return;
	VM_OBJECT_WUNLOCK(object);
	vm_wait(object);
	VM_OBJECT_WLOCK(object);
	if (pages != NULL)
		pctrie_iter_reset(pages);
}

/* a new zero-filled page at pindex; the object is write locked, WAITFAIL may drop it to wait */
static vm_page_t
xg_vm_alloc_obj(vm_object_t object, vm_pindex_t pindex, int req, struct pctrie_iter *pages)
{
	unsigned long long xt = xg_pgstat_now(), x1;
	u_long np = 1;
	vm_page_t m;

	if ((m = xg_vm_alloc_chunk(object, pindex, req, &np)) == NULL) {
		x1 = xg_pgstat_now();
		m = vm_page_alloc_noobj_contig_domain(0, req & (VM_ALLOC_ZERO | VM_ALLOC_NOFREE), 1, 0,
		    ~(vm_paddr_t)0, PAGE_SIZE, 0, object->memattr);
		xg_pgstat_add(XG_PG_PAGE_SINGLE, x1, m == NULL ? 0 : 1);
	}
	if (m == NULL) {
		xg_vm_alloc_wait(object, req, pages);
		return (NULL);
	}
	m->busy_lock = VPB_CURTHREAD_EXCLUSIVE;
	if ((pages != NULL ? vm_page_iter_insert(m, object, pindex, pages) : xg_vm_insert(m, object, pindex)) !=
	    0) {
		m->busy_lock = VPB_UNBUSIED;
		for (u_long i = 1; i < np; i++)
			xg_vm_page_release(m + i);	/* never entered the object: only drop them from the run */
		vm_page_free(m);
		xg_vm_alloc_wait(object, req, pages);	/* or vm_page_grab_iter tries again at once, for ever, with the lock held */
		return (NULL);
	}
	if (np > 1) {
		np = xg_vm_chunk_fill(object, m, pindex, np);
		if (pages != NULL)
			pctrie_iter_reset(pages);	/* the other pages went in behind the iterator */
	}
	if ((req & VM_ALLOC_WIRED) != 0)
		xg_vm_wire(m);
	if ((req & VM_ALLOC_SBUSY) != 0)
		m->busy_lock = VPB_SHARERS_WORD(1);
	xg_pgstat_add(XG_PG_OBJ_ALLOC, xt, np);
	return (m);
}

static int
xg_vm_grab_pflags(int allocflags)
{
	int pflags = allocflags & ~(VM_ALLOC_NOWAIT | VM_ALLOC_WAITOK | VM_ALLOC_WAITFAIL | VM_ALLOC_NOBUSY |
	    VM_ALLOC_IGN_SBUSY | VM_ALLOC_NOCREAT);

	if ((allocflags & VM_ALLOC_NOWAIT) == 0)
		pflags |= VM_ALLOC_WAITFAIL;
	if ((allocflags & VM_ALLOC_IGN_SBUSY) != 0)
		pflags |= VM_ALLOC_SBUSY;
	return (pflags);
}

/* vm_page_grab_sleep: true when the caller should look the page up again */
static bool
xg_vm_grab_sleep(vm_object_t object, vm_page_t m, vm_pindex_t pindex, int allocflags)
{
	if ((allocflags & VM_ALLOC_NOWAIT) != 0)
		return (false);
	if ((allocflags & VM_ALLOC_NOCREAT) == 0)
		vm_page_reference(m);
	if (xg_vm_busy_sleep(object, m, pindex, allocflags, true))
		VM_OBJECT_WLOCK(object);
	return ((allocflags & VM_ALLOC_WAITFAIL) == 0);
}

vm_page_t
vm_page_grab_iter(vm_object_t object, vm_pindex_t pindex, int allocflags, struct pctrie_iter *pages)
{
	vm_page_t m;

	VM_OBJECT_ASSERT_WLOCKED(object);
	for (;;) {
		m = vm_radix_iter_lookup(pages, pindex);
		if (m != NULL) {
			if (xg_vm_trybusy(m, allocflags)) {
				if ((allocflags & VM_ALLOC_WIRED) != 0)
					xg_vm_wire(m);
				break;
			}
			if (!xg_vm_grab_sleep(object, m, pindex, allocflags))
				return (NULL);
			pctrie_iter_reset(pages);
			continue;
		}
		if ((allocflags & VM_ALLOC_NOCREAT) != 0)
			return (NULL);
		m = xg_vm_alloc_obj(object, pindex, xg_vm_grab_pflags(allocflags), pages);
		if (m != NULL) {
			if ((allocflags & VM_ALLOC_ZERO) != 0 && (m->flags & PG_ZERO) == 0)
				pmap_zero_page(m);
			break;
		}
		if ((allocflags & (VM_ALLOC_NOWAIT | VM_ALLOC_WAITFAIL)) != 0)
			return (NULL);
	}
	if ((allocflags & VM_ALLOC_NOBUSY) != 0) {
		if ((allocflags & VM_ALLOC_IGN_SBUSY) != 0)
			xg_vm_sunbusy(m);
		else
			vm_page_xunbusy(m);
	}
	return (m);
}

/* swap objects have no backing store here, so a missing page is a zero-filled one (vm_page_zero_invalid) */
int
vm_page_grab_valid(vm_page_t *mp, vm_object_t object, vm_pindex_t pindex, int allocflags)
{
	struct pctrie_iter pages;
	vm_page_t m;
	int pflags;

	VM_OBJECT_ASSERT_WLOCKED(object);
	vm_page_iter_init(&pages, object);
	pflags = (allocflags & ~(VM_ALLOC_NOBUSY | VM_ALLOC_SBUSY | VM_ALLOC_WIRED | VM_ALLOC_IGN_SBUSY)) |
	    VM_ALLOC_WAITFAIL;
	for (;;) {
		m = vm_radix_iter_lookup(&pages, pindex);
		if (m != NULL) {
			if (!xg_vm_trybusy(m, vm_page_all_valid(m) ? allocflags : 0)) {
				(void)xg_vm_grab_sleep(object, m, pindex, allocflags);
				pctrie_iter_reset(&pages);
				continue;
			}
			if (vm_page_all_valid(m))
				goto out;
			if ((allocflags & VM_ALLOC_NOCREAT) != 0) {
				xg_vm_busy_release(m);
				*mp = NULL;
				return (VM_PAGER_FAIL);
			}
			break;
		}
		if ((allocflags & VM_ALLOC_NOCREAT) != 0) {
			*mp = NULL;
			return (VM_PAGER_FAIL);
		}
		if ((m = xg_vm_alloc_obj(object, pindex, pflags, &pages)) != NULL)
			break;
	}
	if ((m->flags & PG_ZERO) == 0)
		pmap_zero_page(m);
	m->valid = VM_PAGE_BITS_ALL;
out:
	if ((allocflags & VM_ALLOC_WIRED) != 0)
		xg_vm_wire(m);
	if ((allocflags & VM_ALLOC_SBUSY) != 0 && vm_page_xbusied(m))
		atomic_store_rel_int(&m->busy_lock, VPB_SHARERS_WORD(1));
	else if ((allocflags & VM_ALLOC_NOBUSY) != 0)
		xg_vm_busy_release(m);
	*mp = m;
	return (VM_PAGER_OK);
}

void
vm_page_iter_init(struct pctrie_iter *pages, vm_object_t object)
{
	vm_radix_iter_init(pages, &object->rtree);
}

void
vm_page_iter_limit_init(struct pctrie_iter *pages, vm_object_t object, vm_pindex_t limit)
{
	vm_radix_iter_limit_init(pages, &object->rtree, limit);
}

#include "xg_stretch.h"

/* ---- objects ---- */
static vm_object_t
xg_vm_object_new(objtype_t type, vm_pindex_t size, void *handle)
{
	vm_object_t obj = malloc(sizeof(*obj), M_XGVM, M_WAITOK | M_ZERO);

	xg_vm_object_init(obj, type, size);
	obj->handle = handle;
	return (obj);
}

/* drop every page; wired pages lose the object's reference and are freed by their last unwire */
static void
xg_vm_object_free_pages(vm_object_t obj)
{
	const bool gem = obj->type == OBJT_SWAP && obj->resident_page_count != 0;
	const bool stretch = gem && atomic_load_int(&xg_vm_stretch) != 0;
	const u_long had = obj->resident_page_count;
	unsigned long long xt = gem ? xg_pgstat_now() : 0;
	struct xg_vm_freed freed = { NULL, NULL, NULL, 0 };
	struct pctrie_iter pages;
	vm_page_t m;

	VM_OBJECT_WLOCK(obj);
	vm_page_iter_init(&pages, obj);
restart:
	VM_RADIX_FOREACH(m, &pages) {
		if (!vm_page_busy_acquire(m, VM_ALLOC_WAITFAIL)) {
			pctrie_iter_reset(&pages);
			goto restart;
		}
		if (vm_page_iter_remove(&pages, m)) {
			if (!stretch)
				vm_page_free(m);
			else if (xg_vm_page_clear(m))
				xg_vm_freed_add(&freed, m);
		} else if ((m->flags & PG_FICTITIOUS) != 0 && xg_vm_run_find(m->phys_addr) == NULL)
			vm_page_putfake(m);	/* a vm_page_getfake page (dev_pager_free_page) */
	}
	xg_vm_freed_flush(&freed);
	VM_OBJECT_WUNLOCK(obj);
	if (gem)
		xg_pgstat_add(XG_PG_OBJ_FREE, xt, had);
}

static void
xg_vm_object_destroy(vm_object_t obj)
{
	if ((obj->type == OBJT_DEVICE || obj->type == OBJT_MGTDEVICE) && obj->un_pager.devp.ops != NULL)
		obj->un_pager.devp.ops->cdev_pg_dtor(obj->un_pager.devp.handle);
	xg_vm_object_free_pages(obj);
	if (obj->type == OBJT_SG && obj->handle != NULL)
		sglist_free(obj->handle);
	rw_destroy(&obj->lock);
	free(obj, M_XGVM);
}

void
vm_object_reference(vm_object_t obj)
{
	if (obj != NULL)
		refcount_acquire(&obj->ref_count);
}

void
vm_object_deallocate(vm_object_t obj)
{
	bool dev, last;

	if (obj == NULL || obj == kernel_object)
		return;
	dev = obj->type == OBJT_DEVICE || obj->type == OBJT_MGTDEVICE;
	/* device objects leave the handle list under the same lock lookups take, so none revives at zero */
	if (dev)
		sx_xlock(&xg_vm_devsx);
	last = refcount_release(&obj->ref_count);
	if (dev && last && obj->un_pager.devp.handle != NULL)
		TAILQ_REMOVE(&xg_vm_devobjs, obj, pager_object_list);
	if (dev)
		sx_xunlock(&xg_vm_devsx);
	if (last)
		xg_vm_object_destroy(obj);
}

int
vm_object_set_memattr(vm_object_t object, vm_memattr_t memattr)
{
	VM_OBJECT_ASSERT_WLOCKED(object);
	if (object->type == OBJT_DEAD)
		return (KERN_INVALID_ARGUMENT);
	if (!vm_radix_is_empty(&object->rtree))
		return (KERN_FAILURE);
	object->memattr = memattr;
	return (KERN_SUCCESS);
}

/* vm_object.c semantics: wired pages stay but lose their contents unless CLEANONLY, dirty pages stay with it */
void
vm_object_page_remove(vm_object_t object, vm_pindex_t start, vm_pindex_t end, int options)
{
	struct pctrie_iter pages;
	vm_page_t p;

	VM_OBJECT_ASSERT_WLOCKED(object);
	if (object->resident_page_count == 0)
		return;
	vm_page_iter_limit_init(&pages, object, end);
again:
	pctrie_iter_reset(&pages);
	for (p = vm_radix_iter_lookup_ge(&pages, start); p != NULL; p = vm_radix_iter_step(&pages)) {
		if (!xg_vm_tryxbusy(p)) {
			if (xg_vm_busy_sleep(object, p, p->pindex, 0, true))
				VM_OBJECT_WLOCK(object);
			goto again;
		}
		if ((options & OBJPR_VALIDONLY) != 0 && vm_page_none_valid(p)) {
			vm_page_xunbusy(p);
			continue;
		}
		if (vm_page_wired(p)) {
			if ((options & OBJPR_CLEANONLY) == 0) {
				p->valid = 0;
				p->dirty = 0;
			}
			vm_page_xunbusy(p);
			continue;
		}
		if ((options & OBJPR_CLEANONLY) != 0 && !vm_page_none_valid(p) && p->dirty != 0) {
			vm_page_xunbusy(p);
			continue;
		}
		if (vm_page_iter_remove(&pages, p)) {
			if ((p->flags & PG_FICTITIOUS) != 0 && xg_vm_run_find(p->phys_addr) == NULL)
				vm_page_putfake(p);
			else
				vm_page_free(p);
		}
	}
}

vm_object_t
vm_pager_allocate(objtype_t type, void *handle, vm_ooffset_t size, vm_prot_t prot, vm_ooffset_t off,
    struct ucred *cred)
{
	xg_vm_init();
	switch (type) {
	case OBJT_SWAP:
	case OBJT_PHYS:
	case OBJT_SG:
		/* swap: anonymous, zero-filled on first touch; SG: the sglist is kept as the handle */
		return (xg_vm_object_new(type, OFF_TO_IDX(round_page(off + size)), handle));
	default:
		printf("xegfx: vm: vm_pager_allocate of object type %d is not supported\n", type);
		return (NULL);
	}
}

/* ---- device pager objects (device_pager.c) ---- */
static vm_object_t
xg_vm_dev_find(void *handle)
{
	vm_object_t obj;

	TAILQ_FOREACH(obj, &xg_vm_devobjs, pager_object_list)
		if (obj->handle == handle)
			return (obj);
	return (NULL);
}

vm_object_t
cdev_pager_lookup(void *handle)
{
	vm_object_t obj;

	xg_vm_init();
	sx_slock(&xg_vm_devsx);
	obj = xg_vm_dev_find(handle);
	if (obj != NULL)
		refcount_acquire(&obj->ref_count);
	sx_sunlock(&xg_vm_devsx);
	return (obj);
}

vm_object_t
cdev_pager_allocate(void *handle, enum obj_type tp, const struct cdev_pager_ops *ops, vm_ooffset_t size,
    vm_prot_t prot, vm_ooffset_t foff, struct ucred *cred)
{
	vm_object_t obj;
	vm_pindex_t pindex;
	u_short color;

	xg_vm_init();
	if (handle == NULL || (tp != OBJT_DEVICE && tp != OBJT_MGTDEVICE) || (foff & PAGE_MASK) != 0)
		return (NULL);
	size = round_page(size);
	pindex = OFF_TO_IDX(foff) + OFF_TO_IDX(size);
	if (pindex > OBJ_MAX_SIZE || pindex < OFF_TO_IDX(foff) || pindex < OFF_TO_IDX(size))
		return (NULL);
	/* creation holds the list lock across the constructor, so a racing allocate finds the finished object */
	sx_xlock(&xg_vm_devsx);
	obj = xg_vm_dev_find(handle);
	if (obj != NULL) {
		refcount_acquire(&obj->ref_count);
		if (pindex > obj->size)
			obj->size = pindex;
		sx_xunlock(&xg_vm_devsx);
		return (obj);
	}
	obj = xg_vm_object_new((objtype_t)tp, pindex, handle);
	obj->un_pager.devp.ops = ops;
	if (tp == OBJT_DEVICE)
		obj->flags |= OBJ_PG_DTOR;
	if (ops->cdev_pg_populate != NULL)
		obj->flags |= OBJ_POPULATE;
	if (ops->cdev_pg_ctor(handle, size, prot, foff, cred, &color) != 0) {
		sx_xunlock(&xg_vm_devsx);
		obj->un_pager.devp.ops = NULL;	/* no dtor for a failed ctor */
		obj->type = OBJT_DEAD;
		xg_vm_object_destroy(obj);
		return (NULL);
	}
	obj->flags |= OBJ_COLORED;
	obj->pg_color = color;
	obj->un_pager.devp.handle = handle;
	TAILQ_INSERT_TAIL(&xg_vm_devobjs, obj, pager_object_list);
	sx_xunlock(&xg_vm_devsx);
	return (obj);
}

/* ---- kernel VA ---- */
static int
xg_vm_kmap_insert(struct xg_vm_kmap *k)
{
	int error;

	mtx_lock(&xg_vm_mtx);
	error = XG_VM_KMAP_PCTRIE_INSERT(&xg_vm_kmaps, k);
	mtx_unlock(&xg_vm_mtx);
	return (error);
}

/* the kmap containing va; the caller holds xg_vm_mtx */
static struct xg_vm_kmap *
xg_vm_kmap_find_locked(vm_offset_t va)
{
	struct xg_vm_kmap *k = XG_VM_KMAP_PCTRIE_LOOKUP_LE(&xg_vm_kmaps, va);

	return (k != NULL && va < k->kva + k->size ? k : NULL);
}

static struct xg_vm_kmap *
xg_vm_kmap_take(vm_offset_t kva, int kind)
{
	struct xg_vm_kmap *k;

	mtx_lock(&xg_vm_mtx);
	k = XG_VM_KMAP_PCTRIE_LOOKUP(&xg_vm_kmaps, kva);
	if (k != NULL && k->kind == kind)
		XG_VM_KMAP_PCTRIE_REMOVE(&xg_vm_kmaps, kva);
	else
		k = NULL;
	mtx_unlock(&xg_vm_mtx);
	return (k);
}

/*
 * debug.xegfx_vm_kpages (256 by default): the list of the pages of a picture is built from single pages of kernel memory,
 * 128 entries in each, and trimmed right after: 64 of them allocated and freed for one picture of 3840x2160. Each one is a
 * whole IOKit allocation, about 26 us to make and 34 to give back. So up to xg_vm_kpages freed ones stay here, still in
 * the run table, and the next caller that asks for a plain page gets one of them. No lock: a slot is taken and filled
 * by one atomic exchange, and the count and the top are only where to look first.
 */
#define XG_VM_KPAGES_MAX	512u
static struct xg_vm_kmap *xg_kpage_slot[XG_VM_KPAGES_MAX];
static u_int xg_kpage_top;
static int xg_kpage_n;

static bool
xg_vm_kpage_put(struct xg_vm_kmap *k)
{
	u_int top = __atomic_load_n(&xg_kpage_top, __ATOMIC_RELAXED);

	if (k->size != PAGE_SIZE || pmap_page_get_memattr(&k->run->pages[0]) != VM_MEMATTR_DEFAULT ||
	    __atomic_load_n(&xg_kpage_n, __ATOMIC_RELAXED) >= __atomic_load_n(&xg_vm_kpages, __ATOMIC_RELAXED))
		return (false);
	for (u_int i = 0; i < XG_VM_KPAGES_MAX; i++) {
		struct xg_vm_kmap *none = NULL;
		u_int at = (top + i) % XG_VM_KPAGES_MAX;

		if (__atomic_load_n(&xg_kpage_slot[at], __ATOMIC_RELAXED) == NULL &&
		    __atomic_compare_exchange_n(&xg_kpage_slot[at], &none, k, false, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {
			__atomic_fetch_add(&xg_kpage_n, 1, __ATOMIC_RELAXED);
			__atomic_store_n(&xg_kpage_top, at + 1, __ATOMIC_RELAXED);
			return (true);
		}
	}
	return (false);
}

static struct xg_vm_kmap *
xg_vm_kpage_take(void)
{
	u_int top = __atomic_load_n(&xg_kpage_top, __ATOMIC_RELAXED);

	if (__atomic_load_n(&xg_kpage_n, __ATOMIC_RELAXED) <= 0)
		return (NULL);
	for (u_int i = 1; i <= XG_VM_KPAGES_MAX; i++) {
		u_int at = (top - i) % XG_VM_KPAGES_MAX;
		struct xg_vm_kmap *k;

		if (__atomic_load_n(&xg_kpage_slot[at], __ATOMIC_RELAXED) != NULL &&
		    (k = __atomic_exchange_n(&xg_kpage_slot[at], NULL, __ATOMIC_ACQUIRE)) != NULL) {
			__atomic_fetch_sub(&xg_kpage_n, 1, __ATOMIC_RELAXED);
			__atomic_store_n(&xg_kpage_top, at, __ATOMIC_RELAXED);
			return (k);
		}
	}
	return (NULL);
}

static void
xg_vm_kpage_drop(struct xg_vm_kmap *k)
{
	k->run->nlive = 1;
	xg_vm_run_destroy(k->run);
	free(k, M_XGVM);
}

/* pages over a lower limit go back to IOKit; one put away at the same moment by another thread stays until it is asked for */
int
xg_vm_kpages_set(int n)
{
	struct xg_vm_kmap *k;

	if (n < 0 || n > (int)XG_VM_KPAGES_MAX)
		return (EINVAL);
	__atomic_store_n(&xg_vm_kpages, n, __ATOMIC_RELAXED);
	while (__atomic_load_n(&xg_kpage_n, __ATOMIC_RELAXED) > n && (k = xg_vm_kpage_take()) != NULL)
		xg_vm_kpage_drop(k);
	return (0);
}

void *
kmem_alloc_contig(vm_size_t size, int flags, vm_paddr_t low, vm_paddr_t high, u_long alignment,
    vm_paddr_t boundary, vm_memattr_t memattr)
{
	struct xg_vm_kmap *k;
	struct xg_vm_run *r;
	void *kva;

	size = round_page(size);
	if (size == PAGE_SIZE && low == 0 && high == ~(vm_paddr_t)0 && alignment <= PAGE_SIZE && memattr == VM_MEMATTR_DEFAULT &&
	    (k = xg_vm_kpage_take()) != NULL) {
		if (xg_vm_kmap_insert(k) != 0) {	/* no memory for the table: neither would a new page find any */
			xg_vm_kpage_drop(k);
			return (NULL);
		}
		memset(&k->run->pages[0], 0, sizeof(k->run->pages[0]));	/* as in a new run */
		xg_vm_page_init(&k->run->pages[0], k->pa, VM_MEMATTR_DEFAULT);
		k->run->pages[0].ref_count = 1;
		if ((flags & M_ZERO) != 0)
			memset((void *)k->kva, 0, size);
		return ((void *)k->kva);
	}
	if (size == 0 || (k = malloc(sizeof(*k), M_XGVM, M_NOWAIT | M_ZERO)) == NULL)
		return (NULL);
	r = xg_vm_run_alloc(atop(size), low, high, MAX(alignment, PAGE_SIZE), boundary, memattr, XG_RUN_KMEM,
	    &kva);
	if (r == NULL) {
		free(k, M_XGVM);
		return (NULL);
	}
	for (u_long i = 0; i < r->npages; i++)
		r->pages[i].ref_count = 1;	/* kernel memory is wired */
	k->kva = (uint64_t)kva;
	k->size = size;
	k->kind = XG_KM_KMEM;
	k->pa = r->pa;
	k->run = r;
	if (xg_vm_kmap_insert(k) != 0) {
		r->nlive = 1;
		xg_vm_run_destroy(r);
		free(k, M_XGVM);
		return (NULL);
	}
	if ((flags & M_ZERO) != 0)
		memset(kva, 0, size);
	return (kva);
}

void
kmem_free(void *addr, vm_size_t size)
{
	struct xg_vm_kmap *k;

	if (addr == NULL)
		return;
	if ((k = xg_vm_kmap_take((vm_offset_t)addr, XG_KM_KMEM)) == NULL) {
		/* linux_free_kmem sends page addresses here too: they sit in the kernel map range on XNU */
		if (xg_vm_virt_in_dmap((vm_offset_t)addr)) {
			linux_free_pages(PHYS_TO_VM_PAGE(pmap_kextract((vm_offset_t)addr)),
			    (unsigned int)(flsl((long)atop(round_page(size))) - 1));
			return;
		}
		panic("xegfx: vm: kmem_free(%p, %lu) of memory kmem_alloc_contig did not return", addr, (u_long)size);
	}
	if (!xg_vm_kpage_put(k))
		xg_vm_kpage_drop(k);
}

void *
pmap_mapdev_attr(vm_paddr_t pa, vm_size_t size, int mode)
{
	struct xg_vm_kmap *k;
	vm_paddr_t base = trunc_page(pa);
	vm_size_t len = round_page(pa + size) - base;
	void *kva;

	xg_vm_init();
	if ((k = malloc(sizeof(*k), M_XGVM, M_WAITOK | M_ZERO)) == NULL)
		return (NULL);
	k->xm = xg_vm_x_map_phys(base, len, xg_vm_cache((vm_memattr_t)mode), &kva);
	if (k->xm == NULL) {
		free(k, M_XGVM);
		return (NULL);
	}
	k->kva = (uint64_t)kva;
	k->size = len;
	k->kind = XG_KM_DEV;
	k->pa = base;
	if (xg_vm_kmap_insert(k) != 0) {
		xg_vm_x_release(k->xm);
		free(k, M_XGVM);
		return (NULL);
	}
	return ((char *)kva + (pa - base));
}

void
pmap_unmapdev(void *va, vm_size_t size)
{
	struct xg_vm_kmap *k = xg_vm_kmap_take(trunc_page((vm_offset_t)va), XG_KM_DEV);

	if (k == NULL) {
		printf("xegfx: vm: pmap_unmapdev(%p) of an unknown mapping\n", va);
		return;
	}
	xg_vm_x_release(k->xm);
	free(k, M_XGVM);
}

void *
kva_alloc(vm_size_t size)
{
	struct xg_vm_kmap *k;
	void *kva;

	xg_vm_init();
	size = round_page(size);
	if (size == 0 || (k = malloc(sizeof(*k), M_XGVM, M_NOWAIT | M_ZERO)) == NULL)
		return (NULL);
	k->pas = malloc(atop(size) * sizeof(vm_paddr_t), M_XGVM, M_NOWAIT | M_ZERO);
	if (k->pas == NULL || (k->xm = xg_vm_x_reserve(size, &kva)) == NULL)
		goto fail;
	k->kva = (uint64_t)kva;
	k->size = size;
	k->kind = XG_KM_KVA;
	if (xg_vm_kmap_insert(k) != 0) {
		xg_vm_x_release(k->xm);
		goto fail;
	}
	return (kva);
fail:
	free(k->pas, M_XGVM);
	free(k, M_XGVM);
	return (NULL);
}

/* release the qenter mappings that lie wholly in [va, va + n pages); overwritten PTEs need no unmapping */
static void
xg_vm_subs_drop(struct xg_vm_kmap *k, vm_offset_t va, int n)
{
	struct xg_vm_sub **pp, *s, *dead = NULL;

	mtx_lock(&xg_vm_mtx);
	for (pp = &k->subs; (s = *pp) != NULL;) {
		if (s->va >= va && s->va + ptoa(s->npages) <= va + ptoa(n)) {
			*pp = s->next;
			s->next = dead;
			dead = s;
		} else
			pp = &s->next;
	}
	mtx_unlock(&xg_vm_mtx);
	while ((s = dead) != NULL) {
		dead = s->next;
		xg_vm_x_release(s->xm);
		free(s, M_XGVM);
	}
}

void
kva_free(void *addr, vm_size_t size)
{
	struct xg_vm_kmap *k;

	if (addr == NULL)
		return;
	if ((k = xg_vm_kmap_take((vm_offset_t)addr, XG_KM_KVA)) == NULL)
		panic("xegfx: vm: kva_free(%p) of an address kva_alloc did not return", addr);
	xg_vm_subs_drop(k, k->kva, atop(k->size));
	xg_vm_x_release(k->xm);		/* unmaps the whole range, entered pages included */
	free(k->pas, M_XGVM);
	free(k, M_XGVM);
}

static struct xg_vm_kmap *
xg_vm_kva_range(void *va, int count, const char *who)
{
	struct xg_vm_kmap *k;

	mtx_lock(&xg_vm_mtx);
	k = xg_vm_kmap_find_locked((vm_offset_t)va);
	mtx_unlock(&xg_vm_mtx);
	if (k == NULL || k->kind != XG_KM_KVA || (vm_offset_t)va + ptoa(count) > k->kva + k->size)
		panic("xegfx: vm: %s(%p, %d) outside any kva_alloc range", who, va, count);
	return (k);
}

/*
 * vmap() without kva_alloc: the pages go to an address IOKit picks. Overlaying a kva_alloc reservation with
 * kIOMapOverwrite fails on Tahoe (N-221: pmap_qenter panicked on i915's first vmap, its scratch page).
 */
struct xg_vm_vmap {
	LIST_ENTRY(xg_vm_vmap)	link;
	void			*va;
	xg_vm_xmem_t		xm;
};
static LIST_HEAD(, xg_vm_vmap) xg_vm_vmaps = LIST_HEAD_INITIALIZER(xg_vm_vmaps);

void *
xg_vm_vmap_pa(const unsigned long long *pa, unsigned int n, int memattr)
{
	unsigned long long *rp, *rl;
	struct xg_vm_vmap *v;
	unsigned int i, nr = 0;
	void *va = NULL;

	if (n == 0)
		return (NULL);
	rp = malloc(n * sizeof(*rp), M_XGVM, M_WAITOK);
	rl = malloc(n * sizeof(*rl), M_XGVM, M_WAITOK);
	for (i = 0; i < n; i++) {
		if (nr > 0 && rp[nr - 1] + rl[nr - 1] == pa[i]) {
			rl[nr - 1] += PAGE_SIZE;
			continue;
		}
		rp[nr] = pa[i];
		rl[nr++] = PAGE_SIZE;
	}
	v = malloc(sizeof(*v), M_XGVM, M_WAITOK | M_ZERO);
	v->xm = xg_vm_x_map_kernel(rp, rl, nr, xg_vm_cache((vm_memattr_t)memattr), &va);
	free(rp, M_XGVM);
	free(rl, M_XGVM);
	if (v->xm == NULL) {
		free(v, M_XGVM);
		return (NULL);
	}
	v->va = va;
	mtx_lock(&xg_vm_mtx);
	LIST_INSERT_HEAD(&xg_vm_vmaps, v, link);
	mtx_unlock(&xg_vm_mtx);
	return (va);
}

int
xg_vm_vunmap(void *va)
{
	struct xg_vm_vmap *v;

	mtx_lock(&xg_vm_mtx);
	LIST_FOREACH(v, &xg_vm_vmaps, link)
		if (v->va == va) {
			LIST_REMOVE(v, link);
			break;
		}
	mtx_unlock(&xg_vm_mtx);
	if (v == NULL)
		return (-1);
	xg_vm_x_release(v->xm);
	free(v, M_XGVM);
	return (0);
}

/*
 * stage 1 runs this before any GPU work: 0, or the negative step that failed (no panic). Nine pages of one block mapped
 * as 3 + 1 + 5 (pages 0-2, 9, 4-8): three physical segments, one of them longer than a page, the layout where IOKit
 * leaves pages without a page table entry (WTLIntelGfx#26). Every page must be entered before anything touches it.
 */
int
xg_vm_vmap_selftest(void)
{
	static const int pg[9] = { 0, 1, 2, 9, 4, 5, 6, 7, 8 };
	unsigned long long pa[9];
	volatile uint32_t *a, *b;
	char bits[2 * 9];
	unsigned int ent = 0;
	int rc = 0, i;

	bits[0] = '\0';
	a = contigmalloc(10 * PAGE_SIZE, M_XGVM, M_WAITOK | M_ZERO, 0, ~(vm_paddr_t)0, PAGE_SIZE, 0);
	if (a == NULL)
		return (-1);
	for (i = 0; i < 9; i++)
		if ((pa[i] = pmap_kextract((vm_offset_t)a + ptoa(pg[i]))) == 0)
			rc = -2;
	if (rc == 0 && (b = xg_vm_vmap_pa(pa, 9, VM_MEMATTR_WRITE_BACK)) == NULL)
		rc = -3;
	else if (rc == 0) {
		if ((ent = xg_vm_x_entered((const void *)(uintptr_t)b, 9, bits)) != 9)
			rc = -6;
		for (i = 0; i < 9; i++)
			b[i * PAGE_SIZE / 4 + i] = 0x58670000 + i;
		for (i = 0; i < 9; i++)
			if (a[pg[i] * PAGE_SIZE / 4 + i] != 0x58670000 + (uint32_t)i)
				rc = rc ? rc : -4;
		if (xg_vm_vunmap((void *)(uintptr_t)b) != 0)
			rc = rc ? rc : -5;
	}
	contigfree((void *)(uintptr_t)a, 10 * PAGE_SIZE, M_XGVM);
	printf("xegfx: vm: vmap selftest %d (3+1+5 pages, entered %u/9: %s)\n", rc, ent, bits);
	return (rc);
}

/* maps each group of pages with the same memattr in one IOKit mapping over the reserved VA; may block */
void
pmap_qenter(void *va, vm_page_t *ma, int count)
{
	struct xg_vm_kmap *k;
	struct xg_vm_sub *s;
	unsigned long long *pa;
	vm_offset_t base = (vm_offset_t)va;
	int i, j;

	if (count <= 0)
		return;
	k = xg_vm_kva_range(va, count, "pmap_qenter");
	pa = malloc(count * sizeof(*pa), M_XGVM, M_WAITOK);
	for (i = 0; i < count; i++)
		pa[i] = VM_PAGE_TO_PHYS(ma[i]);
	xg_vm_subs_drop(k, base, count);
	for (i = 0; i < count; i = j) {
		for (j = i + 1; j < count && ma[j]->md.pat_mode == ma[i]->md.pat_mode; j++)
			;
		s = malloc(sizeof(*s), M_XGVM, M_WAITOK | M_ZERO);
		s->va = base + ptoa(i);
		s->npages = j - i;
		s->xm = xg_vm_x_map_at(k->xm, (void *)s->va, &pa[i], j - i, xg_vm_cache((vm_memattr_t)ma[i]->md.pat_mode));
		if (s->xm == NULL)
			panic("xegfx: vm: pmap_qenter could not map %d pages at %p", j - i, (void *)s->va);
		mtx_lock(&xg_vm_mtx);
		memcpy(&k->pas[atop(s->va - k->kva)], &pa[i], (j - i) * sizeof(vm_paddr_t));
		s->next = k->subs;
		k->subs = s;
		mtx_unlock(&xg_vm_mtx);
	}
	free(pa, M_XGVM);
}

void
pmap_qremove(void *va, int count)
{
	struct xg_vm_kmap *k;

	if (count <= 0)
		return;
	k = xg_vm_kva_range(va, count, "pmap_qremove");
	if (xg_vm_x_unmap_at(k->xm, va, ptoa(count)) != 0)
		panic("xegfx: vm: pmap_qremove could not unmap %d pages at %p", count, va);
	mtx_lock(&xg_vm_mtx);
	memset(&k->pas[atop((vm_offset_t)va - k->kva)], 0, count * sizeof(vm_paddr_t));
	mtx_unlock(&xg_vm_mtx);
	xg_vm_subs_drop(k, (vm_offset_t)va, count);
}

/* the DMAP is arithmetic, the shim's own ranges are looked up, anything else asks IOKit (which may block) */
vm_paddr_t
pmap_kextract(vm_offset_t va)
{
	struct xg_vm_kmap *k;
	vm_paddr_t pa = 0;
	bool found = false;

	xg_vm_init();
	mtx_lock(&xg_vm_mtx);
	if ((k = xg_vm_kmap_find_locked(va)) != NULL) {
		found = true;
		if (k->kind == XG_KM_KVA)
			pa = k->pas[atop(va - k->kva)] != 0 ? k->pas[atop(va - k->kva)] + (va & PAGE_MASK) : 0;
		else if (k->kind == XG_KM_PAGES && xg_vm_run_loose(k->run))
			pa = k->run->pages[atop(va - k->kva)].phys_addr + (va & PAGE_MASK);
		else
			pa = k->pa + (va - k->kva);
	}
	mtx_unlock(&xg_vm_mtx);
	return (found ? pa : (vm_paddr_t)xg_vm_x_kextract((const void *)va));
}

/* ---- pmap page operations ---- */
void
pmap_zero_page(vm_page_t m)
{
	xg_vm_zero(m);
}

void
pmap_copy_page(vm_page_t src, vm_page_t dst)
{
	memcpy(PHYS_TO_DMAP(VM_PAGE_TO_PHYS(dst)), PHYS_TO_DMAP(VM_PAGE_TO_PHYS(src)), PAGE_SIZE);
}

/*
 * The attribute applies to later mappings (pmap_qenter, user maps). the page's own kernel mapping stays write-back, so moving
 * a RAM page to WC or UC writes its lines back first, as FreeBSD's pmap does when it changes the DMAP.
 */
void
pmap_page_set_memattr(vm_page_t m, vm_memattr_t ma)
{
	vm_memattr_t old = (vm_memattr_t)m->md.pat_mode;

	m->md.pat_mode = ma;
	if (old != ma && ma != VM_MEMATTR_WRITE_BACK && (m->flags & PG_FICTITIOUS) == 0)
		xg_vm_x_flush(PHYS_TO_DMAP(VM_PAGE_TO_PHYS(m)), PAGE_SIZE);
}

/* no managed (user) mappings exist until GEM mmap lands (docs/xg_vm.md) */
bool
pmap_page_is_mapped(vm_page_t m)
{
	return (false);
}

void
pmap_remove_all(vm_page_t m)
{
}

/* wbinvd reaches this CPU only; every Xe-era CPU has clflush, so drm takes this path only as a fallback */
void
pmap_invalidate_cache(void)
{
	static int warned;

	if (!warned) {
		warned = 1;
		printf("xegfx: vm: pmap_invalidate_cache flushes the current CPU only\n");
	}
	wbinvd();
}

/* ---- user memory ---- */
bool
vm_map_range_valid_KBI(vm_map_t map, vm_offset_t start, vm_offset_t end)
{
	return (start < end && end <= XG_VM_MAXUSER);
}

/* single-page user lookups are not used by the GPU stack; vm_fault_quick_hold_pages below wires whole ranges */
vm_page_t
pmap_extract_and_hold(pmap_t pmap, vm_offset_t va, vm_prot_t prot)
{
	return (NULL);
}

/*
 * X5 user page holds for i915 userptr (ANV's VK_EXT_external_memory_host): the range of the calling process is wired
 * through IOKit (the map argument is the shim's proc0 for every process, so the task comes from the thread), and each
 * page gets a one-page USER run so PHYS_TO_VM_PAGE and the vm_page wire counts work as on FreeBSD. LinuxKPI's
 * put_page unwires a page; its last unwire frees the run, and the last run of a hold completes the IOKit wiring. A
 * page held twice (two userptr objects over one buffer) is wired again on its existing run.
 * -1: it failed. -2: the memory is not there any more: nothing is mapped, or the address already belongs to a buffer of the GPU.
 */
int
vm_fault_quick_hold_pages(vm_map_t map, vm_offset_t addr, vm_size_t len, vm_prot_t prot, vm_page_t *ma,
    int max_count)
{
	vm_offset_t start = trunc_page(addr), end = round_page(addr + len);
	int n = (int)atop(end - start), i, gone = 0;
	unsigned long long *pa;
	struct xg_vm_hold *h;

	if (len == 0)
		return (0);
	if (n > max_count || end <= start || end > XG_VM_MAXUSER)
		return (-1);
	xg_vm_init();
	if ((pa = malloc(n * sizeof(*pa), M_XGVM, M_WAITOK)) == NULL)
		return (-1);
	if ((h = malloc(sizeof(*h), M_XGVM, M_WAITOK | M_ZERO)) == NULL) {
		free(pa, M_XGVM);
		return (-1);
	}
	h->refs = 1;	/* this function's own; dropped at the end */
	unsigned long long xt = xg_pgstat_now();
	h->xm = xg_vm_x_hold_user(start, (unsigned int)n, (prot & VM_PROT_WRITE) != 0, pa, &gone);
	if (h->xm == NULL) {
		free(h, M_XGVM);
		free(pa, M_XGVM);
		return (gone ? -2 : -1);
	}
	xg_pgstat_add(XG_PG_HOLD_IOKIT, xt, n);
	unsigned long segs = 1, runs = 0;
	for (i = 1; i < n; i++)
		segs += pa[i] != pa[i - 1] + PAGE_SIZE;
	xt = xg_pgstat_now();
	xg_pgstat_add(XG_PG_HOLD_SEGS, xt, segs);	/* pages = physically contiguous stretches */
	if (atomic_load_int(&xg_vm_hold_block) != 0) {
		int other;

		i = xg_vm_hold_blocks(h, pa, n, ma, &other, &runs);
		if (i < n) {
			static volatile u_int logs;
			if (atomic_fetchadd_int(&logs, 1) < 8)
				printf("xegfx: userptr hold: page %d of 0x%lx (+%d) failed (run kind %d)\n", i,
				    (unsigned long)start, n, other);
			gone = other != 0;
			goto fail;
		}
		xg_pgstat_add(XG_PG_HOLD_BLOCK, xt, runs);
	} else for (i = 0; i < n; i++) {
		struct xg_vm_run *r;

		for (;;) {
			bool dying;
			int other;

			if ((ma[i] = xg_vm_run_wire_user(pa[i], &dying, &other)) != NULL)
				break;
			if (dying) {
				pause("xgvmusr", 1);
				continue;
			}
			if (other != 0) {
				/* a shim page mapped into a process (a GEM buffer's own pages): i915 refuses such userptrs too */
				static volatile u_int logs;
				if (atomic_fetchadd_int(&logs, 1) < 8)
					printf("xegfx: userptr hold: page %d of 0x%lx (+%d) is a shim page (run kind %d), not user memory\n",
					    i, (unsigned long)start, n, other);
				gone = 1;
				goto fail;
			}
			if ((r = xg_vm_run_new(1, XG_RUN_USER)) == NULL)
				goto fail;
			r->pa = pa[i];
			r->hold = h;
			xg_vm_page_init(&r->pages[0], pa[i], VM_MEMATTR_DEFAULT);
			r->pages[0].ref_count = 1;
			atomic_add_int(&h->refs, 1);
			if (xg_vm_run_insert(r) == 0) {
				ma[i] = &r->pages[0];
				break;
			}
			atomic_subtract_int(&h->refs, 1);	/* another hold inserted this page first: wire that one */
			free(r, M_XGVM);
		}
	}
	xg_pgstat_add(XG_PG_HOLD_RUNS, xt, n);
	free(pa, M_XGVM);
	xg_vm_hold_put(h);
	return (n);
fail:
	while (--i >= 0)
		vm_page_unwire(ma[i], PQ_NONE);
	free(pa, M_XGVM);
	xg_vm_hold_put(h);
	return (gone ? -2 : -1);
}

/* GEM mmap into a process needs IOMemoryDescriptor::createMappingInTask on the object's pages (docs/xg_vm.md) */
int
vm_map_find(vm_map_t map, vm_object_t object, vm_ooffset_t offset, vm_offset_t *addr, vm_size_t length,
    vm_offset_t max_addr, int find_space, vm_prot_t prot, vm_prot_t max, int cow)
{
	printf("xegfx: vm: vm_map_find (legacy GEM mmap) is not implemented yet\n");
	return (KERN_NO_SPACE);
}

int
vm_mmap_object(vm_map_t map, vm_offset_t *addr, vm_size_t size, vm_prot_t prot, vm_prot_t maxprot, int flags,
    vm_object_t object, vm_ooffset_t foff, boolean_t writecounted, struct thread *td)
{
	printf("xegfx: vm: vm_mmap_object (DRM mmap) is not implemented yet\n");
	return (ENODEV);
}

int
vm_mmap_to_errno(int rv)
{
	switch (rv) {
	case KERN_SUCCESS:
		return (0);
	case KERN_INVALID_ADDRESS:
	case KERN_NO_SPACE:
		return (ENOMEM);
	case KERN_PROTECTION_FAILURE:
		return (EACCES);
	default:
		return (EINVAL);
	}
}

int
vm_fault_disable_pagefaults(void)
{
	return (curthread_pflags_set(TDP_NOFAULTING | TDP_RESETSPUR));
}

void
vm_fault_enable_pagefaults(int save)
{
	curthread_pflags_restore(save);
}

/*
 * XNU's copyin resolves faults by sleeping; FreeBSD's _nofault variants may fail instead, so they fail inside a
 * critical section (where sleeping is not allowed) and otherwise copy normally.
 */
int
copyin_nofault(const void * __restrict udaddr, void * _Nonnull __restrict kaddr, size_t len)
{
	if (curthread->td_critnest != 0)
		return (EFAULT);
	return (copyin(udaddr, kaddr, len));
}

int
copyout_nofault(const void * _Nonnull __restrict kaddr, void * __restrict udaddr, size_t len)
{
	if (curthread->td_critnest != 0)
		return (EFAULT);
	return (copyout(kaddr, udaddr, len));
}

/* cache zones need uma_zalloc to call the import function, which xg_mem.c's zones do not do yet */
uma_zone_t
uma_zcache_create(const char *name, int size, uma_ctor ctor, uma_dtor dtor, uma_init zinit, uma_fini zfini,
    uma_import zimport, uma_release zrelease, void *arg, int flags)
{
	xg_unimpl("uma_zcache_create");
}

/* ---- the FreeBSD DMAP as lookups: XNU gives kexts no direct map of RAM ---- */

void *
xg_vm_phys_to_kva(vm_paddr_t pa)
{
	struct xg_vm_run *r = xg_vm_run_find(pa);
	struct xg_vm_pmap *p, *n;
	struct xg_vm_kmap *k;
	vm_paddr_t page = trunc_page(pa);
	void *kva;

	if (r != NULL && r->kva != NULL)
		return (r->kva + (pa - r->pa));
	mtx_lock(&xg_vm_mtx);
	p = XG_VM_PMAP_PCTRIE_LOOKUP(&xg_vm_pmaps, page);
	mtx_unlock(&xg_vm_mtx);
	if (p != NULL)
		return ((char *)p->kva + (pa & PAGE_MASK));
	/* first CPU access to a page the shim did not allocate: a one-page IOKit mapping, kept until the page's last wiring
	 * goes (xg_vm_kept_take); this may block */
	if (curthread->td_critnest != 0)
		printf("xegfx: vm: PHYS_TO_DMAP(0x%lx) maps a page inside a critical section\n", (u_long)pa);
	n = malloc(sizeof(*n), M_XGVM, M_WAITOK | M_ZERO);
	k = malloc(sizeof(*k), M_XGVM, M_WAITOK | M_ZERO);
	if ((n->xm = xg_vm_x_map_phys(page, PAGE_SIZE, XG_VM_CACHE_DEFAULT, &kva)) == NULL)
		panic("xegfx: vm: cannot map physical page 0x%lx", (u_long)page);
	n->pa = page;
	n->kva = kva;
	k->kva = (uint64_t)kva;
	k->size = PAGE_SIZE;
	k->kind = XG_KM_PMAP;
	k->pa = page;
	k->xm = NULL;		/* owned by the pmap entry */
	mtx_lock(&xg_vm_mtx);
	p = XG_VM_PMAP_PCTRIE_LOOKUP(&xg_vm_pmaps, page);
	if (p == NULL && XG_VM_PMAP_PCTRIE_INSERT(&xg_vm_pmaps, n) == 0) {
		if (XG_VM_KMAP_PCTRIE_INSERT(&xg_vm_kmaps, k) == 0) {
			n->km = k;
			k = NULL;	/* else the mapping still works; only DMAP_TO_PHYS falls back to IOKit */
		}
		xg_vm_kept_n++;
		xg_vm_kept_made++;
		xg_vm_kept_other += r == NULL;
		p = n;
		n = NULL;
	}
	kva = p != NULL ? p->kva : NULL;
	mtx_unlock(&xg_vm_mtx);
	free(k, M_XGVM);
	if (n != NULL) {		/* raced with another mapper, or no trie node: use theirs or fail */
		xg_vm_x_release(n->xm);
		free(n, M_XGVM);
		if (p == NULL)
			panic("xegfx: vm: no memory to record the mapping of 0x%lx", (u_long)page);
	}
	return ((char *)kva + (pa & PAGE_MASK));
}

vm_paddr_t
xg_vm_kva_to_phys(vm_offset_t va)
{
	return (pmap_kextract(va));
}

int
xg_vm_virt_in_dmap(vm_offset_t va)
{
	struct xg_vm_kmap *k;
	int in;

	mtx_lock(&xg_vm_mtx);
	k = xg_vm_kmap_find_locked(va);
	in = k != NULL && (k->kind == XG_KM_PAGES || k->kind == XG_KM_PMAP);
	mtx_unlock(&xg_vm_mtx);
	return (in);
}
