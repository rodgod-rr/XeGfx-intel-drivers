// clang -Wall -Wextra -Werror -o /tmp/t tools/tests/test_xe_boost.c && /tmp/t
#include "../../kexts/XeGfxAccel/accel/xe_boost.h"
#include <stdio.h>
static int bad; static void eq(const char *w, int a, int b) { printf("%s %s: %d\n", a == b ? "ok " : "BAD", w, a); bad |= a != b; }
static int run(struct xe_boost_run *r, uint64_t from, int n, uint64_t step, uint64_t max) { int k = 0; for (int i = 0; i < n; i++) k += xe_boost_keep(r, from + i * step, 200, max); return k; }
int main(void)
{
    struct xe_boost_run a = {0}, b = {0}, c = {0}, d = {0};
    eq("animation of 0.8 s keeps every late frame", run(&a, 1000, 50, 16, 1500), 50);
    eq("video of 10 s keeps the first 1.5 s", run(&b, 1000, 600, 17, 1500), 89);
    eq("no limit keeps all", run(&c, 1000, 600, 17, 0), 600);
    eq("still steady right after", xe_boost_keep(&b, 1000 + 599 * 17 + 200, 200, 1500), 0);
    eq("a new load after a gap", xe_boost_keep(&b, 1000 + 599 * 17 + 200 + 201, 200, 1500), 1);
    eq("late frames 201 apart are separate loads", run(&d, 1000, 100, 201, 1500), 100);
    return bad;
}
