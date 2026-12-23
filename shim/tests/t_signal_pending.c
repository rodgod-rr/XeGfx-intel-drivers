/*
 * <wtl> project: xegfx | author: watchthelight </wtl>
 * A wait loop that only looks at signal_pending() (drm_syncobj, dma-fence, i915_request_wait) must end when the thread's
 * sleep was interrupted. XNU's signals never reach the shadow thread's signal lists, so the loop used to sleep again, and
 * once another thread was ending the process, when every sleep returns at once, it span for good. The loop here is the
 * one of drm_syncobj_array_wait_timeout().
 */
// extract: xkpi/src/lkpi/linux_schedule.c linux_signal_pending linux_signal_pending_state
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>

#define TASK_INTERRUPTIBLE 1
#define TASK_UNINTERRUPTIBLE 2
#define TASK_NORMAL 3
#define ERESTARTSYS 512
#define MPASS(x) do { } while (0)
#define PROC_LOCK(p) do { } while (0)
#define PROC_UNLOCK(p) do { } while (0)
typedef unsigned sigset_t_;
#define sigset_t sigset_t_
#define SIGSETOR(a, b) ((a) |= (b))
#define SIGSETNAND(a, b) ((a) &= ~(b))
#define SIGISEMPTY(a) ((a) == 0)
struct proc { sigset_t p_siglist; };
struct thread { struct proc *td_proc; sigset_t td_siglist, td_sigmask; };
struct task_struct { struct thread *task_thread; int bsd_interrupt_value; };
static struct proc p0;
static struct thread td0 = { .td_proc = &p0 }, td1 = { .td_proc = &p0 };
static struct task_struct me = { .task_thread = &td0 }, other = { .task_thread = &td1 };
#define current (&me)

#include "t_signal_pending.inc"

static int bad, sleeps, interrupt_at;
#define CHECK(c) do { if (!(c)) { printf("check failed: %s (line %d)\n", #c, __LINE__); bad = 1; } } while (0)

/* what linux_schedule_timeout() leaves behind when XNU cut the sleep short */
static long
sleep_once(long timeout)
{
	if (++sleeps >= interrupt_at)
		me.bsd_interrupt_value = -EINTR;
	return (timeout);
}

static long
wait_loop(int state)
{
	long timeout = 1000;

	sleeps = 0;
	do {
		if (linux_signal_pending_state(state, current))
			return (-ERESTARTSYS);
		timeout = sleep_once(timeout);
	} while (sleeps < 50);
	return (timeout);
}

int
main(void)
{
	interrupt_at = 3;
	CHECK(wait_loop(TASK_INTERRUPTIBLE) == -ERESTARTSYS && sleeps == 3);
	/* the call that follows starts clean */
	me.bsd_interrupt_value = 0;
	CHECK(!linux_signal_pending(&me));
	/* an uninterruptible wait goes on, whatever is pending */
	CHECK(wait_loop(TASK_UNINTERRUPTIBLE) == 1000 && sleeps == 50);
	/* only the thread itself may look at its own mark; the shim's own signals still count */
	other.bsd_interrupt_value = -EINTR;
	CHECK(!linux_signal_pending(&other));
	me.bsd_interrupt_value = 0;
	td0.td_siglist = 4;
	CHECK(linux_signal_pending(&me));
	td0.td_sigmask = 4;
	CHECK(!linux_signal_pending(&me));
	return (bad);
}
