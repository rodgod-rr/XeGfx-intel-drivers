#!/bin/bash
# Programs that close while the GPU is down for a sleep (issue 64), with the code of xkpi/src/i915/intel_guc_submission.c as it is, the
# gates of xg_i915_pm.c and a make-believe GuC that only knows the contexts registered with it since it was loaded: none may be asked
# about that it never heard of, nothing may be left held, and nobody may wait for a GPU on its way down.
# The file to test may be given: test_xg_guc_gone.sh <intel_guc_submission.c>; "-" runs without the planted mistakes.
set -euo pipefail
R="$(cd "$(dirname "$0")/../.." && pwd)"; S="${1:-$R/xkpi/src/i915/intel_guc_submission.c}"; T=$(mktemp -d); trap 'rm -r "$T"' EXIT
fn() { awk -v f="$2" '$0 ~ "(^|[ *])" f "\\(" && /^[a-z]/ && !/;$/ { p = 1 } p { print } p && /^}/ { exit }' "$1"; }
cat > "$T/top.c" <<'C'
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned u32; typedef unsigned intel_engine_mask_t; typedef int intel_wakeref_t;
#define unlikely(x) (x)
#define likely(x) (x)
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, y) ((x) = (y))
#define GEM_BUG_ON(x) ((void)0)
#define container_of(p, t, m) ((t *)((char *)(p) - offsetof(t, m)))
struct list_head { struct list_head *next, *prev; };
#define INIT_LIST_HEAD(h) ((h)->next = (h)->prev = (h))
#define list_empty(h) ((h)->next == (h))
static void list_add_tail(struct list_head *n, struct list_head *h) { n->prev = h->prev; n->next = h; h->prev->next = n; h->prev = n; }
static void list_del_init(struct list_head *n) { n->prev->next = n->next; n->next->prev = n->prev; INIT_LIST_HEAD(n); }
#define list_first_entry_or_null(h, t, m) (list_empty(h) ? NULL : container_of((h)->next, t, m))
struct kref { int n; }; static bool kref_get_unless_zero(struct kref *k) { return k->n ? ++k->n : 0; }
struct work_struct { int x; }; struct intel_wakeref { int n; }; typedef struct { int held; } spinlock_t;
struct intel_guc; struct intel_gt { struct intel_wakeref wakeref; };
struct intel_context { struct kref ref; struct intel_guc *guc; struct { u32 id; struct list_head link; } guc_id; struct list_head destroyed_link;
	struct { spinlock_t lock; bool destroyed, registered; } guc_state; bool made, freed, pinned; };
#define IDS 64
struct intel_guc { struct intel_gt gt; bool ready, off; struct intel_context *context_lookup[IDS];
	struct { spinlock_t lock; struct list_head destroyed_contexts; struct work_struct destroyed_worker; } submission_state; };
static struct intel_guc G; static struct intel_context C[IDS];
#define NOID (~0u)
static int bad, refused, outstanding, answers[IDS], nanswers; static bool known[IDS], queued;
static void die(const char *why) { printf("BAD  %s\n", why); exit(9); }
/* another processor: what it does just before this one gets the list's lock, or empties the table */
static void (*before_lock)(void), (*before_table)(void);
static void other(void (**f)(void)) { void (*g)(void) = *f; *f = NULL; if (g) g(); }
#define spin_lock_irqsave(l, f) do { (void)(f); if ((l) == &G.submission_state.lock) other(&before_lock); if ((l)->held++) die("a lock taken twice"); } while (0)
#define spin_unlock_irqrestore(l, f) ((l)->held--)
#define xa_lock_irqsave(x, f) ((void)(f))
#define xa_unlock_irqrestore(x, f) ((void)(f))
#define xa_lock(x) ((void)0)
#define xa_unlock(x) ((void)0)
#define xa_for_each(x, i, e) for ((i) = 0; (i) < IDS; (i)++) if (((e) = (*(x))[i]))
#define xa_destroy(x) do { other(&before_table); memset(*(x), 0, sizeof *(x)); } while (0)
#define ce_to_guc(ce) ((ce)->guc)
#define guc_to_gt(g) (&(g)->gt)
#define guc_submission_initialized(g) true
#define submission_disabled(g) ((g)->off)
#define intel_guc_is_ready(g) ((g)->ready)
#define context_guc_id_invalid(ce) ((ce)->guc_id.id == NOID)
#define ctx_id_mapped(g, id) ((g)->context_lookup[id] != NULL)
#define intel_context_is_pinned(ce) ((ce)->pinned)
#define intel_context_is_child(ce) false
#define __guc_reset_context(ce, s) ((void)(s))
#define intel_context_put(ce) ((ce)->ref.n--)
#define set_context_destroyed(ce) ((ce)->guc_state.destroyed = true)
#define clr_context_destroyed(ce) ((ce)->guc_state.destroyed = false)
#define context_destroyed(ce) ((ce)->guc_state.destroyed)
#define set_context_registered(ce) ((ce)->guc_state.registered = true)
#define clr_context_registered(ce) ((ce)->guc_state.registered = false)
static void __release_guc_id(struct intel_guc *g, struct intel_context *ce) { if (ce->guc_id.id != NOID) g->context_lookup[ce->guc_id.id] = NULL; ce->guc_id.id = NOID; }
#define release_guc_id(g, ce) __release_guc_id(g, ce)
static void __guc_context_destroy(struct intel_context *ce) { if (ce->freed) die("a context freed twice"); ce->freed = true; }
/* the gates of xg_i915_pm.c, and the gt's reference that needs them */
typedef struct { int v; } atomic_t; static atomic_t xg_rpm_users; static void *xg_pm_owner;
#define current ((void *)&G)
#define atomic_read(a) ((a)->v)
#define atomic_dec(a) ((a)->v--)
#define atomic_try_cmpxchg(a, o, n) ((a)->v == *(o) ? ((a)->v = (n), true) : (*(o) = (a)->v, false))
#define XG_RPM_DOWN (-(1 << 30))
bool xg_rpm_try_get(void); void xg_rpm_put(void);
static void __intel_gt_pm_get(struct intel_gt *g) { if (!g->wakeref.n++ && !xg_rpm_try_get()) die("the worker waits for a GPU on its way down, and the way down for the worker"); }
static void intel_gt_pm_put(struct intel_gt *g) { if (!--g->wakeref.n) xg_rpm_put(); }
#define intel_wakeref_put_async(w) intel_gt_pm_put(container_of(w, struct intel_gt, wakeref))
#define with_intel_gt_pm(g, w) for ((w) = 1, __intel_gt_pm_get(g); (w); intel_gt_pm_put(g), (w) = 0)
#define queue_work(q, w) (queued = true)
/* the GuC: an answer comes only for what it knows */
static int deregister_context(struct intel_context *ce, u32 id) { outstanding++; if (!known[id]) { refused++; return 0; } known[id] = false; answers[nanswers++] = (int)(ce - C); return 0; }
static void guc_flush_destroyed_contexts(struct intel_guc *guc);
C
cat > "$T/end.c" <<'C'
static void guc_answers(void) { for (int i = 0; i < nanswers; i++) { struct intel_context *ce = &C[answers[i]]; outstanding--; intel_gt_pm_put(&G.gt); __release_guc_id(&G, ce); __guc_context_destroy(ce); } nanswers = 0; }
static void work(void) { while (queued) { queued = false; destroyed_worker_func(&G.submission_state.destroyed_worker); } guc_answers(); }
static void make(int i, bool sent) { struct intel_context *ce = &C[i]; memset(ce, 0, sizeof *ce); ce->made = true; ce->ref.n = 1; ce->guc = &G; ce->guc_id.id = (u32)i; INIT_LIST_HEAD(&ce->guc_id.link); INIT_LIST_HEAD(&ce->destroyed_link); if (sent) { G.context_lookup[i] = ce; known[i] = ce->guc_state.registered = true; } }
static void closes(int i) { if (!--C[i].ref.n) guc_context_destroy(&C[i].ref); }
static void sleep_down(void) { xg_rpm_users.v += XG_RPM_DOWN; G.ready = false; memset(known, 0, sizeof known); }
static void wake_up(void) { intel_guc_submission_reset(&G, 0); G.ready = true; xg_rpm_users.v -= XG_RPM_DOWN; }
static void start(void) { memset(&G, 0, sizeof G); memset(C, 0, sizeof C); memset(known, 0, sizeof known); INIT_LIST_HEAD(&G.submission_state.destroyed_contexts); G.ready = true; xg_rpm_users.v = 0; refused = outstanding = nanswers = 0; queued = false; before_lock = before_table = NULL; }
static void check(const char *n, int closed) { int f = 0; for (int i = 0; i < IDS; i++) f += C[i].freed;
	const bool ok = !refused && !outstanding && !G.gt.wakeref.n && !xg_rpm_users.v && f == closed && list_empty(&G.submission_state.destroyed_contexts);
	printf(ok ? "ok   %s\n" : "BAD  %s: the GuC refused %d, %d answers never came, %d references left, %d of %d freed\n", n, refused, outstanding, G.gt.wakeref.n + xg_rpm_users.v, f, closed); bad |= !ok; }
static void late_add(void) { G.submission_state.lock.held = 0; list_add_tail(&C[5].destroyed_link, &G.submission_state.destroyed_contexts); C[5].ref.n = 0; }
static void late_close(void) { closes(6); }
int main(void) {
	start(); for (int i = 1; i < 5; i++) make(i, true); closes(1); closes(2); work(); check("awake: two programs close, the GuC is told and answers", 2);
	start(); for (int i = 1; i < 9; i++) make(i, true); sleep_down(); closes(1); closes(2); closes(3); work(); wake_up(); work(); make(9, true); closes(9); work(); check("three close during the sleep, one after the wake", 4);
	start(); for (int i = 1; i < 9; i++) make(i, true); closes(1); xg_rpm_users.v = XG_RPM_DOWN; work(); xg_rpm_users.v = 0; sleep_down(); wake_up(); make(9, true); closes(9); work(); check("one closes on the way down: nobody waits", 2);
	start(); make(1, true); make(2, true); closes(1); xg_rpm_users.v = XG_RPM_DOWN; work(); xg_rpm_users.v = 0; closes(2); work(); check("the way down is called off: the GuC is told later", 2);
	start(); make(5, true); sleep_down(); before_lock = late_add; wake_up(); make(9, true); closes(9); work(); check("one is just being put in the list as it is emptied", 2);
	start(); make(6, true); sleep_down(); before_table = late_close; wake_up(); make(9, true); closes(9); work(); check("one closes just before the table is emptied", 2);
	start(); make(1, true); make(2, false); sleep_down(); closes(2); wake_up(); closes(1); work(); check("never registered, or not since the wake: freed at once", 2);
	start(); make(1, true); make(2, true); G.off = true; memset(known, 0, sizeof known); closes(1); intel_guc_submission_reset(&G, 0); G.off = false; closes(2); work(); check("an ordinary reset is as it was", 2);
	return bad; }
C
run() { { cat "$T/top.c"; for f in xg_rpm_try_get xg_rpm_put; do fn "$R/xkpi/src/i915/xg_i915_pm.c" $f | sed "1s/^/$([ $f = xg_rpm_put ] && echo void || echo bool) /"; done
	for f in guc_lrc_desc_unpin deregister_destroyed_contexts destroyed_worker_func guc_context_destroy intel_guc_submission_reset guc_flush_destroyed_contexts; do fn "$1" $f; done; cat "$T/end.c"; } > "$T/t.c"
	xcrun clang -Wall -Wno-unused -fsanitize=address,undefined -fno-sanitize-recover=all -g -o "$T/t" "$T/t.c" && "$T/t"; }
bad=0; [ "$S" = - ] && S="$R/xkpi/src/i915/intel_guc_submission.c" && ONLY=1; run "$S" || bad=1; [ -n "${ONLY:-}" ] && exit $bad
plant() { # <what> <python expression on s>
	python3 -I -c "
import sys
s=open(sys.argv[1],encoding='utf-8').read(); n=$2
assert n!=s, 'nothing planted'
open(sys.argv[2],'w',encoding='utf-8').write(n)" "$S" "$T/m.c"
	if run "$T/m.c" > "$T/o" 2>&1; then echo "BAD  not caught: $1"; bad=1; else echo "ok   caught: $1 ($(grep -m1 -E '^BAD|error:' "$T/o" | cut -c6-120))"; fi; }
plant "as in Linux, the list stays full after the sleep" "s.replace('''sleep finds a GPU that is never idle (issue 64).
	 */
	guc_flush_destroyed_contexts(guc);''','''*/''')"
plant "the worker waits for the GPU" "s.replace('if (!xg_rpm_try_get())\n\t\treturn;','').replace('\txg_rpm_put();\n','')"
plant "the worker keeps its reference" "s.replace('\txg_rpm_put();\n','')"
plant "the list is looked at without its lock" "s.replace('for (;;) {\n\t\tspin_lock_irqsave(&guc->submission_state.lock','while (!list_empty(&guc->submission_state.destroyed_contexts)) {\n\t\tspin_lock_irqsave(&guc->submission_state.lock')"
plant "the list is emptied before the table" "s.replace('''	/* GuC is blown away, drop all references to contexts */
	xa_destroy(&guc->context_lookup);

	/*
	 * XeGfx''','''	guc_flush_destroyed_contexts(guc); xa_destroy(&guc->context_lookup); return;
	/*
	 * XeGfx''')"
[ $bad = 0 ] && echo "all ok"; exit $bad
