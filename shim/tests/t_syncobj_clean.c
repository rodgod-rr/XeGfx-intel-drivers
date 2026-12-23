/*
 * A binary syncobj wait tells its caller whether every fence signalled without an error; Mesa then leaves out the call
 * that asks whether one of its contexts was reset. A lost error here would be a failed frame taken for a good one.
 */
// extract: xkpi/src/drm/drm_syncobj.c xg_syncobj_entries_clean
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL 1
#define DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT 2
#define READ_ONCE(x) (*(volatile __typeof__(x) *)&(x))
struct dma_fence { bool signaled, container; int error; };
struct syncobj_wait_entry { struct dma_fence *fence; };
static bool dma_fence_is_signaled(struct dma_fence *f) { return f->signaled; }
static bool dma_fence_is_container(struct dma_fence *f) { return f->container; }

#include "t_syncobj_clean.inc"

static int bad;
#define CHECK(c) do { if (!(c)) { printf("check failed: %s (line %d)\n", #c, __LINE__); bad = 1; } } while (0)

int
main(void)
{
	struct dma_fence ok = { true, false, 0 }, ok2 = ok, hung = { true, false, -5 }, victim = { true, false, -11 },
	    busy = { false, false, 0 }, chain = { true, true, 0 };
	const uint32_t all = DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL | DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT;
#define C(fl, ...) ({ struct syncobj_wait_entry e[] = { __VA_ARGS__ }; xg_syncobj_entries_clean(e, sizeof e / sizeof *e, fl); })
	CHECK(C(all, { &ok }) == 1);
	CHECK(C(all, { &ok }, { &ok2 }) == 1);
	CHECK(C(all, { &hung }) == 0);
	CHECK(C(all, { &victim }) == 0);
	CHECK(C(all, { &ok }, { &hung }) == 0);
	CHECK(C(all, { &hung }, { &ok }) == 0);
	CHECK(C(all, { &busy }) == 0);
	CHECK(C(all, { &chain }) == 0);          /* a container does not carry its members' errors */
	CHECK(C(all, { NULL }) == 0);
	CHECK(C(0, { &ok }, { &hung }) == 0);    /* waiting for any: the caller asks */
	if (!bad) printf("ok\n");
	return bad;
}
