#!/bin/bash
# The flight recorder (boot-arg xegfxbox): the samples and their text (shim/include/xg_box.h) and the program that writes them out (tools/xgbox.c), against a
# pretended kernel side. Nothing on this machine is asked or changed. HDR=<file>, SRC=<file>: another xg_box.h or xgbox.c, for planted mistakes.
set -u
R=$(cd "$(dirname "$0")/../.." && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; cp "${HDR:-$R/shim/include/xg_box.h}" "$T/xg_box.h"; cp "${SRC:-$R/tools/xgbox.c}" "$T/xgbox.c"
cat > "$T/unit.c" <<'C'
#include <stdio.h>
#include <limits.h>
#define XGBOX_TEST
#include "xgbox.c"
static int bad; static struct xg_box b;
#define OK(c, n) do { int ok_ = (c); printf("%s %s\n", ok_ ? "ok  " : "BAD ", n); bad |= !ok_; } while (0)
static struct xg_box_sample at(unsigned i) { struct xg_box_sample s = { 0 }; s.ms = 1000 + i * 100ull; s.irqs = i * 7; s.handled = i * 5; s.submits = i * 3; s.tsc = i * 1000ull; s.temp = 50; for (int k = 0; k < 5; k++) s.pc[k] = i * 100ull * k; return s; }
static size_t line(char *t, size_t n, const struct xg_box_sample *s, const struct xg_box_sample *p) { return (size_t)snprintf(t, n, XG_BOX_FMT, XG_BOX_ARGS(s, p)); }
int main(void) {
	char t[1024], o[1024]; unsigned long long last = 0; struct xg_box_sample s, p;
	OK(!xg_box_get(&b, 0) && !xg_box_get(&b, 1), "an empty recorder has no sample");
	for (unsigned i = 1; i <= 1000; i++) { s = at(i); xg_box_add(&b, &s); }
	OK(xg_box_get(&b, 1000) && xg_box_get(&b, 1000)->irqs == 7000 && xg_box_get(&b, 1000)->seq == 1000, "the newest sample");
	OK(xg_box_get(&b, 1000 - XG_BOX_RING + 1) && xg_box_get(&b, 1000 - XG_BOX_RING + 1)->seq == 1000 - XG_BOX_RING + 1, "the oldest one kept");
	OK(!xg_box_get(&b, 1000 - XG_BOX_RING) && !xg_box_get(&b, 1001), "one overwritten, and one not there yet");
	line(t, sizeof t, xg_box_get(&b, 1000), xg_box_get(&b, 999));
	OK(!strcmp(t, "#1000 101.000 late 100 irq +7/5 sub +3 in 0 ref 0 idle 0 MHz owed 0 resets 0 cpu 50 C pc2 0 pc3 10 pc6 20 pc8 30 pc10 40\n"), "a line");
	s = at(1000); p = at(999); s.pc[1] = ~0ull; p.pc[2] = s.pc[2] + 5; s.pc[3] = p.pc[3] + 99999; s.hot = 1; s.down = s.awake = 1; line(t, sizeof t, &s, &p);
	OK(strstr(t, "50 C HOT pc2 0 pc3 0 pc6 0 pc8 100 ") && strstr(t, " down "), "a counter that is not there, one that went back, one too fast");
	memset(&s, 0xff, sizeof s); memset(&p, 0, sizeof p); s.users = s.exec = s.g2h = INT_MIN; s.temp = -128; s.ms = ~0ull >> 10;
	printf("     the longest line has %zu characters\n", line(t, sizeof t, &s, &p)); OK(line(t, sizeof t, &s, &p) < XG_BOX_LINE, "the longest line fits");
	OK(!xg_box_gone(10 * XG_BOX_LIMIT_MS, 0), "a recorder that never came or said goodbye is not missed");
	OK(!xg_box_gone(5000 + XG_BOX_LIMIT_MS - 1, 5000) && xg_box_gone(5000 + XG_BOX_LIMIT_MS, 5000) && !xg_box_gone(4000, 5000), "one that stays away is, at the limit");
	OK(fresh("#5 a\n#6 b\n#7 c\n", o, sizeof o, &last) == 15 && last == 7, "the first look takes everything");
	OK(fresh("#6 b\n#7 c\n#8 d\n", o, sizeof o, &last) && !strcmp(o, "#8 d\n") && last == 8, "the next one only what is new");
	OK(fresh("#12 e\n", o, sizeof o, &last) && !strcmp(o, "== 3 samples missing\n#12 e\n"), "a gap is said");
	OK(fresh("#13 f\n#14 no end", o, sizeof o, &last) && !strcmp(o, "#13 f\n") && last == 13, "half a line waits for its end");
	OK(mark(o, sizeof o) > 40 && !strncmp(o, "== 20", 5) && strstr(o, " MB swap "), "the hour and the memory");
	return bad; }
C
# the program itself: its sysctl is a kernel side that takes 10 samples for each time it is asked, and its clock does not wait
cat > "$T/side.h" <<'C'
#include <stdio.h>
#include <sys/sysctl.h>
#include <time.h>
static int side(const char *n, void *old, size_t *ol, void *new, size_t nl);
static int rest(const struct timespec *t, struct timespec *r);
C
cat > "$T/side.c" <<'C'
#undef sysctlbyname
#undef nanosleep
static struct xg_box k; static int asks, rests;
static int side(const char *n, void *old, size_t *ol, void *new, size_t nl) {
	FILE *f; (void)nl;
	if (strcmp(n, "debug.xegfx_box")) return sysctlbyname(n, old, ol, new, nl);
	if (getenv("NOBOX")) return errno = ENOENT, -1;
	if (new) { if ((f = fopen(getenv("TOLD"), "a"))) { fprintf(f, "%d ", *(int *)new); fclose(f); } return 0; }
	size_t at = 0; int lose = asks == 5 ? 300 : 10;
	for (int i = 0; i < lose; i++) { struct xg_box_sample s = { 0 }; s.ms = k.n * 100; xg_box_add(&k, &s); }
	asks++;
	for (unsigned long long i = k.n > 127 ? k.n - 126 : 2; i <= k.n; i++) at += (size_t)snprintf((char *)old + at, *ol - at, XG_BOX_FMT, XG_BOX_ARGS(xg_box_get(&k, i), xg_box_get(&k, i - 1)));
	*ol = at + 1; return 0; }
static int rest(const struct timespec *t, struct timespec *r) { (void)t; (void)r; if (++rests >= atoi(getenv("ROUNDS"))) raise(SIGTERM); return 0; }
C
CC="xcrun clang -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-variable -fsanitize=address,undefined -fno-sanitize-recover=all -g -I $T"; bad=0
$CC -o "$T/unit" "$T/unit.c" || exit 1; "$T/unit" || bad=1
ok() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "BAD  $1 ($2, expected $3)"; bad=1; fi; }
{ echo '#include "side.h"'; echo '#define sysctlbyname side'; echo '#define nanosleep rest'; cat "$T/xgbox.c"; cat "$T/side.c"; } > "$T/prog.c"; sed 's/(4u << 20)/20000u/' "$T/prog.c" > "$T/small.c"
$CC -o "$T/prog" "$T/prog.c" && $CC -o "$T/small" "$T/small.c" || exit 1
mkdir "$T/a" "$T/b"; TOLD=$T/told ROUNDS=4 "$T/prog" "$T/a" 2> "$T/err"; ok "it ends well" "$? $(wc -c < "$T/err" | tr -d ' ')" "0 0"
ok "it says before each write and each wait, and goodbye" "$(cat "$T/told")" "1 2 1 2 1 2 1 2 0 "
ok "every sample once and in order" "$(grep -oE '^#[0-9]+' "$T/a/box-1.txt" | tr -d '#' | tr '\n' ' ')" "$(seq 2 40 | tr '\n' ' ')"; ok "the other file is not made before it is its turn" "$(ls "$T/a")" box-1.txt
TOLD=$T/told2 ROUNDS=40 "$T/small" "$T/b"; ok "a full file: the two take turns and none grows past its size" "$(ls "$T/b" | tr '\n' ' ')$(find "$T/b" -size +20000c | wc -l | tr -d ' ')" "box-1.txt box-2.txt 0"
ok "what was lost between two looks is said" "$(mkdir "$T/c"; TOLD=$T/told4 ROUNDS=9 "$T/prog" "$T/c"; grep -c '^== 173 samples missing' "$T/c/box-1.txt")" 1
NOBOX=1 TOLD=$T/told3 ROUNDS=3 "$T/prog" "$T/a" 2> "$T/err"; ok "without xegfxbox it leaves at once, and says why" "$? $(grep -c debug.xegfx_box "$T/err")" "1 1"
[ $bad = 0 ] && echo "all ok"; exit $bad
