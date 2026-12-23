// The GPU clock floor for late composites: whether this late one keeps the floor up. A run of late composites with no gap longer than
// the hold time is one load; past `max` it is not an animation but something steady (a video, a game), and the floor is let go until the
// run ends. max 0 = no limit. All in the same time unit. Outside the kernel: tools/tests/test_xe_boost.c
#pragma once
#include <stdint.h>
struct xe_boost_run { uint64_t last, since; };
static inline int xe_boost_keep(struct xe_boost_run *r, uint64_t now, uint64_t hold, uint64_t max)
{
    if (!r->last || now - r->last > hold) r->since = now;
    r->last = now;
    return !max || now - r->since <= max;
}
