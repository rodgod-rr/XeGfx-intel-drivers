#!/bin/bash
# When an app's window goes through the tiled stand-in: the rules of plugin/xg_apptile.h, the file itself.
set -euo pipefail
R="$(cd "$(dirname "$0")/../.." && pwd)"; T=$(mktemp -d); trap 'rm -r "$T"' EXIT
cat > "$T/t.c" <<'C'
#include <stdio.h>
#include "xg_apptile.h"
static int bad, n;
static void is(const char *w, long got, long want) { n++; if (got != want) { bad++; printf("ERRO %s: %ld, esperado %ld\n", w, got, want); } }
enum { W = 1920, H = 1080, A = W * H, S = 1000000 };
int main(void)
{
    xg_at t; memset(&t, 0, sizeof t); int c = 0; uint64_t now = S;
    /* what pays: one whole layer hardly, three do, a small corner once does not */
    is("one layer, copied whole, kernel", xg_at_gain(A, A, A, 1) > 0, 0);
    is("three layers", xg_at_gain(3ull * A, A, A, 1) > .15 * .78 * 3 * A, 1);
    is("three layers, Vulkan's copy", xg_at_gain(3ull * A, A, A, 0) > 0, 1);
    is("two layers cleared first", xg_at_gain(2ull * A, A, 0, 1) > 0, 1);
    is("a corner once, a read of the whole", xg_at_gain(A / 20, A / 20, A, 1) > 0, 0);
    /* it is off until two counted ones gained */
    is("starts off", xg_at_want(&t, W, H, 1, now, &c), 0); is("counts the first", c, 1);
    xg_at_result(&t, W, H, 1, 3ull * A, A, A, 1); is("one gain is not enough", xg_at_want(&t, W, H, 1, now += 8 * S, &c), 0);
    xg_at_result(&t, W, H, 1, 3ull * A, A, A, 1); is("two are", xg_at_want(&t, W, H, 1, now += 8 * S, &c), 1);
    /* a window being resized: a size never seen starts as the last ones of its format did, for half a second */
    is("a new size right after is on", xg_at_want(&t, W, H - 1, 1, now, &c), 1); is("and counted", c, 1);
    xg_at_result(&t, W, H - 1, 1, A / 20, A / 20, A, 1); is("a loss there stops the next sizes", xg_at_want(&t, W, H - 2, 1, now += 8 * S, &c), 0);
    is("not the size that gained", xg_at_want(&t, W, H, 1, now += 8 * S, &c), 1);
    xg_at_result(&t, W, H - 3, 1, 3ull * A, A, A, 1); is("a size nobody asked about says nothing", xg_at_want(&t, W, H - 4, 1, now += 8 * S, &c), 0);
    for (int i = 0; i < 2; i++) { xg_at_want(&t, W, H - 10 - i, 1, now += 8 * S, &c); xg_at_result(&t, W, H - 10 - i, 1, A + A / 4, A, 0, 1); }
    is("two new sizes that gained turn the third on", xg_at_want(&t, W, H - 12, 1, now += 8 * S, &c), 1);
    /* what new sizes showed in their first command buffers lasts: the next resize starts with it, however late */
    is("an hour later it is still on", xg_at_want(&t, W, H - 13, 1, now += 3600000ull * S, &c), 1); is("and still counted", c, 1);
    xg_at_result(&t, W, H - 13, 1, A / 20, A / 20, A, 1); is("until a new size loses", xg_at_want(&t, W, H - 14, 1, now += 8 * S, &c), 0);
    /* gains of a size that is not new any more say so for half a second only */
    for (int i = 0; i < 6; i++) xg_at_want(&t, W, H - 15, 1, now += 8 * S, &c);
    for (int i = 0; i < 2; i++) xg_at_result(&t, W, H - 15, 1, 3ull * A, A, A, 1);
    is("gains of an old size, right after", xg_at_want(&t, W, H - 16, 1, now += 8 * S, &c), 1);
    is("half a second later it is off", xg_at_want(&t, W, H - 17, 1, now += 600ull * S, &c), 0);
    is("another format too", xg_at_want(&t, W, H, 2, now, &c), 0);
    /* a neutral one keeps it on, a loss turns it off at once and two gains bring it back */
    xg_at_result(&t, W, H, 1, A + A / 20, A, A, 1); is("hardly any gain keeps it", xg_at_want(&t, W, H, 1, now += 8 * S, &c), 1);
    xg_at_result(&t, W, H, 1, A / 20, A / 20, A, 1); is("a loss turns it off", xg_at_want(&t, W, H, 1, now += 8 * S, &c), 0);
    xg_at_result(&t, W, H, 1, 3ull * A, A, A, 1); is("back after one", xg_at_want(&t, W, H, 1, now += 8 * S, &c), 0);
    xg_at_result(&t, W, H, 1, 3ull * A, A, A, 1); is("back after two", xg_at_want(&t, W, H, 1, now += 8 * S, &c), 1);
    /* how many are counted: 1 in 16 while it runs, and the first after a rest */
    int k = 0; for (int i = 0; i < 160; i++) { xg_at_want(&t, W, H, 1, now += 8 * S, &c); k += c; } is("counted of 160", k, 10);
    int m = 0; for (int i = 0; i < 10; i++) { xg_at_want(&t, W, H, 1, now += 300ull * S, &c); m += c; } is("after a rest", m, 10);
    /* straight again: 1 in 8, and once one gained the very next is counted too, so it turns on at the second */
    xg_at_result(&t, W, H, 1, A / 20, A / 20, A, 1); k = 0; for (int i = 0; i < 160; i++) { is("straight", xg_at_want(&t, W, H, 1, now += 8 * S, &c), 0); k += c; } is("counted of 160, straight", k, 20);
    int w = 0; for (;; w++) { if (xg_at_want(&t, W, H, 1, now += 8 * S, &c)) break; if (c) xg_at_result(&t, W, H, 1, 3ull * A, A, A, 1); if (w > 40) break; } is("turns on within 9", w <= 9, 1);
    /* more sizes than places: the oldest goes, its late answer is ignored */
    for (int i = 0; i < XG_AT_SIZES; i++) xg_at_want(&t, 1000 + i, 700, 1, now += S, &c);
    xg_at_result(&t, W, H, 1, 3ull * A, A, A, 1); is("a size that lost its place", xg_at_find(&t, W, H, 1, 0) == NULL, 1);
    is("starts off again", xg_at_want(&t, W, H, 1, now += 600ull * S, &c), 0);
    printf("%d conferidas, %d erradas\n", n, bad); return bad != 0;
}
C
${CC:-clang} -std=c11 -Wall -Werror -I"$R/plugin" "$T/t.c" -o "$T/t" && "$T/t"
