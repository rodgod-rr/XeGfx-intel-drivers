/*
 * XeGfx: LinuxKPI's spinlock.h, but spin_unlock() gives the mutex back before it lets preemption in again.
 * local_bh_enable() ends a critical section here (sched_unpin() in xg_sched.c), and XNU switches threads in that very
 * call when one that should run at once became runnable under the lock. FreeBSD calls it first, where it only counts;
 * here the thread then left its CPU with the mutex still taken, and whoever wanted it inside another spinlock spun with
 * preemption off until it came back. No caller can tell the difference: neither step waits, and nothing touches the
 * lock after the release. Two inlines of FreeBSD's header keep its order: atomic_dec_and_lock_irqsave() when the count
 * went up again, and the spinlock_irqsave guard, which nothing here uses.
 * <wtl> project: xegfx | author: watchthelight </wtl>
 */
#ifndef _XG_SPINLOCK_H_
#define _XG_SPINLOCK_H_
#include_next <linux/spinlock.h>
#undef spin_unlock
#define spin_unlock(_l) do {		\
	if (SPIN_SKIP())		\
		break;			\
	mtx_unlock(_l);			\
	local_bh_enable();		\
} while (0)
#endif
