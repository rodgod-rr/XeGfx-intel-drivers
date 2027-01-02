/*
 * Pages of a GEM object in stretches (debug.xegfx_vm_stretch, on by default). The pages of a new
 * object already come from the store 16 at a time (xg_vm_alloc_chunk), but i915 then asked for them, and gave them back,
 * one by one: per page an object lock, a tree walk and a busy round on the way in, and on the way out the lock and the
 * tree of all runs, twice. A 3840x2160 picture has 8100 pages. Here one visit covers what is left of the run the first
 * page is in. Every page keeps its own wiring count, as before, so the switch may change at any time: pages taken one
 * way can go back the other.
 *
 * Included by shim/src/fbsd/xg_vm.c after the page grabs, and by g15/teste_trechos.c with a small stand-in for it.
 */
#ifndef _XG_STRETCH_H_
#define _XG_STRETCH_H_

/*
 * The object's pages from pindex on, wired once each: what is left of the chunk the first one is in, up to max pages, as
 * the stretches that are next to each other in memory, at most maxseg pages and nseg of them. Returns how many, 0 when
 * the first page cannot be had. The pages after it are taken only when they are in the object at the next indexes, valid
 * and not busy; anything else ends the visit and is left to vm_page_grab_valid. The object is write locked: its pages can
 * neither leave it nor lose their run meanwhile, and a page structure of the same run that is not in this object is only
 * read. One look at the table of runs for the whole visit, also for a loose chunk (xg_loose.h), which has several.
 */
int
xg_vm_obj_stretches(vm_object_t object, u_long pindex, u_long max, u_long maxseg, struct xg_vm_seg *seg, int nseg)
{
	struct xg_vm_run *r;
	vm_page_t m = NULL;
	u_long i, n = 1;
	int s = 0;

	VM_OBJECT_WLOCK(object);
	if (vm_page_grab_valid(&m, object, pindex, VM_ALLOC_NORMAL | VM_ALLOC_NOBUSY | VM_ALLOC_WIRED) !=
	    VM_PAGER_OK) {
		VM_OBJECT_WUNLOCK(object);
		return (0);
	}
	seg[0].m = m;
	seg[0].n = 1;
	if (max > 1 && (r = xg_vm_run_whole(xg_vm_run_find(m->phys_addr))) != NULL && r->kind == XG_RUN_PAGES)
		n = MIN(max, r->npages - (u_long)(m - r->pages));
	for (i = 1; i < n; i++) {
		vm_page_t p = m + i;

		if (p->object != object || p->pindex != pindex + i || !vm_page_all_valid(p) ||
		    atomic_load_int(&p->busy_lock) != VPB_UNBUSIED)
			break;
		if (p->phys_addr != p[-1].phys_addr + PAGE_SIZE || seg[s].n >= maxseg) {
			if (s + 1 >= nseg)
				break;
			seg[++s].m = p;
			seg[s].n = 0;
		}
		xg_vm_wire(p);
		seg[s].n++;
	}
	VM_OBJECT_WUNLOCK(object);
	return (s + 1);
}

/*
 * Drops one wiring from each page at pa, pa + 4096 ... that is in the same run, up to max pages; returns how many (at
 * least 1). A page not dropped yet keeps the run, so the run is good until the last one goes, and not touched after it.
 */
u_long
xg_vm_put_stretch(vm_paddr_t pa, u_long max, int dirty, int accessed)
{
	struct xg_vm_run *r = xg_vm_run_find(pa);
	vm_page_t m;
	u_long i, n;

	if (r == NULL)
		panic("xegfx: vm: pages at 0x%lx given back, which the shim does not own", (u_long)pa);
	m = xg_vm_run_page(r, pa);
	n = (r->kind != XG_RUN_PAGES && r->kind != XG_RUN_PART) || max < 2 ? 1 : MIN(max, r->npages - atop(pa - r->pa));
	for (i = 0; i < n; i++, m++) {
		if (dirty)
			vm_page_dirty(m);
		if (accessed)
			vm_page_reference(m);
		linux_free_pages(m, 0);
	}
	return (n);
}

/*
 * Freed pages counted per run while an object is emptied, and taken off the run's live count once. The run cannot go
 * before the flush. A page still to be freed cannot have its structure inside a run flushed earlier, so the kept
 * addresses are enough to tell whether the next page belongs to the same run.
 */
struct xg_vm_freed {
	struct xg_vm_run *r;
	vm_page_t	lo, hi;
	u_long		n;
};

static void
xg_vm_freed_flush(struct xg_vm_freed *f)
{
	if (f->n != 0 && atomic_fetchadd_long(&f->r->nlive, -(long)f->n) == f->n)
		xg_vm_run_destroy(f->r);
	f->r = NULL;
	f->n = 0;
}

static void
xg_vm_freed_add(struct xg_vm_freed *f, vm_page_t m)
{
	if (f->r == NULL || m < f->lo || m >= f->hi) {
		xg_vm_freed_flush(f);
		if ((f->r = xg_vm_run_whole(xg_vm_run_find(m->phys_addr))) == NULL)
			panic("xegfx: vm: free of page %p (pa 0x%lx) the shim does not own", m, (u_long)m->phys_addr);
		f->lo = f->r->pages;
		f->hi = f->lo + f->r->npages;
	}
	if (f->r->kind != XG_RUN_FICT)
		f->n++;
}

#endif
