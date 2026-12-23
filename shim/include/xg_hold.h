/*
 * User page holds in blocks (debug.xegfx_hold_block, off by default). vm_fault_quick_hold_pages used to give every page
 * of a process's buffer its own run: two or three lock round trips, a trie insert and a malloc each, about 0.6 us a
 * page and 300 us of a Mission Control submission. Here a physically contiguous stretch is one run, the runs are cut from
 * slabs of up to 16 KiB, and the table lock is taken once per batch.
 *
 * A run now has pages that come and go on their own, so a page may lose its last wiring and be held again while its
 * neighbours keep the run. That is only safe when the last unwire, the live count and the table change together: for these
 * pages all of it happens under xg_vm_mtx (xg_vm_user_unwire), and vm_page_free is never called on them.
 *
 * Included by shim/src/fbsd/xg_vm.c after the run table, and by g15/teste_hold.c with a small stand-in for it.
 */
#ifndef _XG_HOLD_H_
#define _XG_HOLD_H_

#define	XG_PAGE_USERBLK	0x5b	/* vm_page.pool (vm_phys's free pool index, unused here): page of a block run */
#define	XG_SLAB_BYTES	(16384 - 64)
#define	XG_HOLD_BATCH	64	/* runs per lock hold */

struct xg_vm_slab {
	volatile u_int	refs;		/* one per run in the table, one while it is being filled */
	struct xg_vm_hold *hold;
};

static void
xg_vm_slab_put(struct xg_vm_slab *s)
{
	if (atomic_fetchadd_int(&s->refs, -1) == 1) {
		xg_vm_hold_put(s->hold);
		free(s, M_XGVM);
	}
}

static inline bool
xg_vm_page_is_userblk(vm_page_t m)
{
	return (m->pool == XG_PAGE_USERBLK);
}

/* drops one wiring of a block run's page; the last one of the last page takes the run out of the table */
static void
xg_vm_user_unwire(vm_page_t m)
{
	struct xg_vm_run *r = m->plinks.uma.slab;
	bool last = false;
	u_int old;

	mtx_lock(&xg_vm_mtx);
	old = atomic_fetchadd_int(&m->ref_count, -1);
	if (VPRC_WIRE_COUNT(old) == 0)
		panic("xegfx: vm: unwire of unwired user page %p", m);
	if (VPRC_WIRE_COUNT(old) == 1 && atomic_fetchadd_long(&r->nlive, -1) == 1) {
		XG_VM_RUN_PCTRIE_REMOVE(&xg_vm_runs, r->pa);
		last = true;
	}
	mtx_unlock(&xg_vm_mtx);
	if (last)
		xg_vm_slab_put(r->slab);
}

/* another wiring on a page already in the table, with xg_vm_mtx held; false: a one-page run on its way out, wait */
static bool
xg_vm_user_rewire(struct xg_vm_run *r, vm_page_t m)
{
	u_int x = atomic_load_int(&m->ref_count);

	if (xg_vm_page_is_userblk(m)) {
		if (VPRC_WIRE_COUNT(x) == 0)
			atomic_add_long(&r->nlive, 1);
		atomic_add_int(&m->ref_count, 1);
		return (true);
	}
	do {
		if (VPRC_WIRE_COUNT(x) == 0)
			return (false);
	} while (!atomic_fcmpset_int(&m->ref_count, &x, x + 1));
	return (true);
}

/*
 * Holds pa[0..n) for h. Returns how many pages are in ma[]: n, or fewer when it failed (the caller unwires those);
 * *other is then the kind of the run that is not user memory, or 0. *runs counts the runs made.
 */
static int
xg_vm_hold_blocks(struct xg_vm_hold *h, const unsigned long long *pa, int n, vm_page_t *ma, int *other, u_long *runs)
{
	const size_t one = sizeof(struct xg_vm_run) + sizeof(struct vm_page);
	struct xg_vm_slab *s = NULL;
	char *p = NULL;
	size_t left = 0;
	int i = 0, nomem = 0;
	bool stop = false;

	*other = 0;
	while (i < n && !stop) {
		bool wait = false;
		int batch = XG_HOLD_BATCH;

		if (left < one) {
			if (s != NULL)
				xg_vm_slab_put(s);
			left = MIN((size_t)XG_SLAB_BYTES - sizeof(*s), (size_t)(n - i) * one);
			s = malloc(sizeof(*s) + left, M_XGVM, M_WAITOK | M_ZERO);
			s->refs = 1;
			s->hold = h;
			atomic_add_int(&h->refs, 1);
			p = (char *)(s + 1);
		}
		mtx_lock(&xg_vm_mtx);
		while (i < n && batch-- > 0) {
			struct xg_vm_run *r = XG_VM_RUN_PCTRIE_LOOKUP_LE(&xg_vm_runs, pa[i]), *next;
			u_long k = 1, max, j;

			if (r != NULL && pa[i] < r->pa + ptoa(r->npages)) {
				vm_page_t m = &r->pages[atop(pa[i] - r->pa)];

				if (r->kind != XG_RUN_USER) {
					*other = r->kind;
					stop = true;
					break;
				}
				if (!xg_vm_user_rewire(r, m)) {
					wait = true;
					break;
				}
				ma[i++] = m;
				continue;
			}
			if (left < one)
				break;		/* next slab */
			max = MIN((left - sizeof(*r)) / sizeof(struct vm_page), (u_long)(n - i));
			if (max > 1 && pa[i + 1] == pa[i] + PAGE_SIZE) {
				next = XG_VM_RUN_PCTRIE_LOOKUP_GE(&xg_vm_runs, pa[i]);
				if (next != NULL)
					max = MIN(max, (u_long)atop(next->pa - pa[i]));
				while (k < max && pa[i + k] == pa[i] + ptoa(k))
					k++;
			}
			r = (struct xg_vm_run *)p;
			r->pa = pa[i];
			r->npages = k;
			r->nlive = k;
			r->kind = XG_RUN_USER;
			r->slab = s;
			for (j = 0; j < k; j++) {
				vm_page_t m = &r->pages[j];

				xg_vm_page_init(m, pa[i] + ptoa(j), VM_MEMATTR_DEFAULT);
				m->ref_count = 1;
				m->pool = XG_PAGE_USERBLK;
				m->plinks.uma.slab = r;
			}
			if (XG_VM_RUN_PCTRIE_INSERT(&xg_vm_runs, r) != 0) {
				/* no memory for a trie node: the slab space, zeroed as a new one, serves the next try */
				memset(p, 0, sizeof(*r) + k * sizeof(struct vm_page));
				wait = true;
				stop = ++nomem > 100;
				break;
			}
			for (j = 0; j < k; j++)
				ma[i + j] = &r->pages[j];
			atomic_add_int(&s->refs, 1);
			p += sizeof(*r) + k * sizeof(struct vm_page);
			left -= sizeof(*r) + k * sizeof(struct vm_page);
			i += (int)k;
			(*runs)++;
		}
		mtx_unlock(&xg_vm_mtx);
		if (wait && !stop)
			pause("xgvmusr", 1);
	}
	if (s != NULL)
		xg_vm_slab_put(s);
	return (i);
}
#endif
