#!/bin/bash
# The two gates of xkpi/src/i915/xg_i915_pm.c on the host: the code between "the gates" and "the GGTT entries" is taken
# from the file as it is and raced by 12 threads against a thread that closes and opens them, for 3 seconds.
set -euo pipefail
R="$(cd "$(dirname "$0")/../.." && pwd)"; T=$(mktemp -d); trap 'rm -r "$T"' EXIT
sed -n '/^\/\* --- the gates --- \*\//,/^\/\* --- the GGTT entries in use --- \*\//p' "$R/xkpi/src/i915/xg_i915_pm.c" > "$T/gates.inc"
grep -q '^xg_gates_open' "$T/gates.inc" || { echo "gates not found"; exit 1; }
cat > "$T/t.c" <<'C'
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
typedef struct { _Atomic int v; } atomic_t;
#define ATOMIC_INIT(x) { x }
#define atomic_read(a) atomic_load(&(a)->v)
#define atomic_inc(a) atomic_fetch_add(&(a)->v, 1)
#define atomic_dec(a) atomic_fetch_sub(&(a)->v, 1)
#define atomic_sub(i, a) atomic_fetch_sub(&(a)->v, (i))
#define atomic_try_cmpxchg(a, o, n) atomic_compare_exchange_strong(&(a)->v, (o), (n))
#define READ_ONCE(x) (*(volatile __typeof__(x) *)&(x))
#define WRITE_ONCE(x, y) (*(volatile __typeof__(x) *)&(x) = (y))
#define likely(x) (x)
#define unlikely(x) (x)
#define smp_mb() atomic_thread_fence(memory_order_seq_cst)
#define smp_mb__after_atomic() smp_mb()
struct task_struct { int x; };
static __thread struct task_struct me;
#define current (&me)
static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t c = PTHREAD_COND_INITIALIZER;
static _Atomic long slept, stuck;
/* a waiter that is not woken within 5 s is a lost wakeup */
#define wait_event(q, cond) do { struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); ts.tv_sec += 5; slept++; \
    pthread_mutex_lock(&m); while (!(cond)) if (pthread_cond_timedwait(&c, &m, &ts)) { if (!(cond)) { stuck++; pthread_mutex_unlock(&m); exit(3); } } \
    pthread_mutex_unlock(&m); } while (0)
#define wait_event_killable(q, cond) ({ wait_event(q, cond); 0; })
#define wake_up_all(q) do { pthread_mutex_lock(&m); pthread_cond_broadcast(&c); pthread_mutex_unlock(&m); } while (0)
#define XG_RPM_DOWN (-(1 << 30))
static atomic_t xg_rpm_users = ATOMIC_INIT(0), xg_exec_in = ATOMIC_INIT(0);
static int xg_exec_closed; static struct task_struct *xg_pm_owner;
#include "gates.inc"
static _Atomic int down, inside, inexec, bad, stop; static _Atomic long refs, tries, no, execs, cycles, busy;
static void hw(void) { inside++; if (down) bad++; for (volatile int i = 0; i < 60; i++) { } if (down) bad++; inside--; }
static void *user(void *a) {
    unsigned s = (unsigned)(long)a * 7919 + 1;
    while (!stop) { s = s * 1103515245u + 12345u; const unsigned k = s >> 28;
        if (k < 6) { xg_rpm_get(); hw(); if (k < 3) { xg_rpm_get(); hw(); xg_rpm_put(); } if (k == 4) { xg_rpm_get_held(); hw(); xg_rpm_put(); } xg_rpm_put(); refs++; }
        else if (k < 10) { tries++; if (xg_rpm_try_get()) { hw(); xg_rpm_put(); } else no++; }
        else { if (xg_exec_enter()) abort(); inexec++; if (down) bad++; xg_rpm_get(); hw(); xg_rpm_put(); inexec--; xg_exec_leave(); execs++; }
        if (k == 15) usleep(50); }
    return NULL; }
static void *pm(void *a) {
    while (!stop) { usleep(300);
        WRITE_ONCE(xg_exec_closed, 1); smp_mb();
        while (atomic_read(&xg_exec_in)) sched_yield();
        int z, i; for (i = 0; i < 200000; i++) { z = 0; if (atomic_try_cmpxchg(&xg_rpm_users, &z, XG_RPM_DOWN)) break; }
        if (i == 200000) { busy++; xg_gates_open(); continue; }
        WRITE_ONCE(xg_pm_owner, current); down = 1; usleep(20);
        if (inside || inexec) bad++;
        xg_rpm_get(); if (!xg_rpm_try_get()) bad++; xg_rpm_put();      /* the owner passes, one reference stays over the opening */
        WRITE_ONCE(xg_pm_owner, NULL); usleep(100); WRITE_ONCE(xg_pm_owner, current);
        down = 0; cycles++; xg_gates_open(); xg_rpm_put(); }
    return NULL; }
int main(void) {
    pthread_t t[13]; for (long i = 0; i < 12; i++) pthread_create(&t[i], NULL, user, (void *)i); pthread_create(&t[12], NULL, pm, NULL);
    sleep(3); stop = 1; for (int i = 0; i < 13; i++) pthread_join(t[i], NULL);
    printf("cycles %ld (still in use %ld), references %ld, tries %ld (%ld refused), submissions %ld, waits %ld, bad %d, left %d %d\n",
        (long)cycles, (long)busy, (long)refs, (long)tries, (long)no, (long)execs, (long)slept, (int)bad, atomic_read(&xg_rpm_users), atomic_read(&xg_exec_in));
    if (bad || atomic_read(&xg_rpm_users) || atomic_read(&xg_exec_in) || cycles < 100 || !slept || !no) { printf("FAIL\n"); return 1; }
    printf("ok\n"); return 0; }
C
cc -O2 -Wall -Wno-unused-function -I"$T" -o "$T/t" "$T/t.c" && "$T/t"
