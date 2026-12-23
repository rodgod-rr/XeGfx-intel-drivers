/*
 * <wtl> project: xegfx | author: watchthelight </wtl>
 * The remote ioctl names an open device instance by number, and only the process that opened it may use it. The copyin
 * between the check and the use can sleep for as long as the caller likes (its page can come from a slow file), and by
 * then the number can belong to another process: the owner has to count where the file is taken. ioctl(2) on the node
 * itself has no such rule, a child may use a descriptor it inherited.
 */
// extract: shim/src/xnu/xg_fd.cpp xg_fd_minor xg_fd_makedev xg_fd_inst_of
// extract: shim/src/fbsd/xg_fd.c xg_fd_inst_fget xg_fd_inst_owner xg_fd_sync_nonblock xg_fd_dev_ioctl
// extract: shim/src/xnu/xg_fd.cpp xg_fd_d_ioctl xg_fd_remote_ioctl
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <sys/types.h>
#include "xg_fd.h"

#undef FIONBIO
#define IOC_VOID 0x20000000ul
#define IOC_OUT 0x40000000ul
#define IOC_IN 0x80000000ul
#define IOCPARM_MASK 0x1ffful
#define IOCPARM_MAX (IOCPARM_MASK + 1)
#define IOCPARM_LEN(x) (((x) >> 16) & IOCPARM_MASK)
#define IOCGROUP(x) (((x) >> 8) & 0xff)
#define CMD(dir, g, n, len) ((dir) | (unsigned long)(len) << 16 | (unsigned long)(g) << 8 | (n))
#define FIONBIO CMD(IOC_IN, 'f', 126, 4)
#define FNONBLOCK 4
typedef uint64_t user_addr_t;
typedef char *caddr_t;
typedef unsigned int u_int;
struct proc;

struct fileops { int unused; };
extern "C" struct fileops linuxfileops;
struct fileops linuxfileops;
struct ucred;
struct thread { struct ucred *td_ucred; };
static struct thread self_thread, *curthread = &self_thread;
struct file { const char *name; void *f_data; const struct fileops *f_ops; u_int f_flag; int f_count, calls; };
static bool fhold(struct file *fp) { fp->f_count++; return true; }
static void fdrop(struct file *fp, struct thread *) { fp->f_count--; }
static void atomic_set_int(u_int *p, u_int v) { *p |= v; }
static void atomic_clear_int(u_int *p, u_int v) { *p &= ~v; }

enum { XI_FREE, XI_LOOKUP, XI_OPENING, XI_OPEN };
struct xg_fd_inst { int xi_state, xi_pid; struct file *xi_fp; };
static struct xg_fd_inst xg_fd_insts[XG_FD_NINST];
static int locked;
static void xg_fd_lock(void) { locked++; }
static void xg_fd_unlock(void) { locked--; }

int (*xg_fd_map_ioctl)(void *lfile, void *key, unsigned long cmd, void *data);
static int map_calls;
static int map_ioctl(void *, void *key, unsigned long, void *) { map_calls++; ((struct file *)key)->calls++; return 0; }

/* the ioctl of the file: it answers with one more than it got */
static int
fo_ioctl(struct file *fp, unsigned long, void *data, struct ucred *, struct thread *)
{
	fp->calls++;
	++*(int *)data;
	return 0;
}

static int pid;
static int proc_selfpid(void) { return pid; }
static void (*while_asleep)(void);	/* what other threads do while the copyin waits for its page */
static int copyins, allocs;
static int
copyin(user_addr_t from, void *to, size_t len)
{
	copyins++;
	if (while_asleep != nullptr)
		while_asleep();
	memcpy(to, (void *)(uintptr_t)from, len);
	return 0;
}
static int copyout(const void *from, user_addr_t to, size_t len) { memcpy((void *)(uintptr_t)to, from, len); return 0; }
static void *IOMalloc(size_t n) { allocs++; return malloc(n); }
static void IOFree(void *p, size_t) { allocs--; free(p); }
struct xg_fd_wait_save { int unused; };
static void xg_fd_rebase_wait(unsigned long, char *, xg_fd_wait_save *) {}
static void xg_fd_restore_wait(const xg_fd_wait_save *) {}
static int xg_fd_ioctl_note(int, unsigned long, int error) { return error; }
static int xg_fd_ioctl_errno(int error) { return error; }

#include "t_remote_ioctl.inc"

static int bad;
#define CHECK(c) do { if (!(c)) { printf("check failed: %s (line %d)\n", #c, __LINE__); bad = 1; } } while (0)

enum { ATTACKER = 100, VICTIM = 200, CHILD = 300, INST = 5 };
static struct file own = { "own", nullptr, &linuxfileops, 0, 1, 0 };
static struct file own2 = { "own2", nullptr, &linuxfileops, 0, 1, 0 };
static struct file foreign = { "foreign", nullptr, &linuxfileops, 0, 1, 0 };

static void open_as(int who, struct file *fp) { xg_fd_insts[INST] = { XI_OPEN, who, fp }; }
static void node_close(void) { xg_fd_insts[INST] = { XI_FREE, xg_fd_insts[INST].xi_pid, nullptr }; }
static void close_then_victim_opens(void) { node_close(); open_as(VICTIM, &foreign); }
static void close_then_reopen(void) { node_close(); open_as(ATTACKER, &own2); }

static int
remote(int who, unsigned long cmd, void *arg)
{
	int error;

	pid = who;
	own.calls = own2.calls = foreign.calls = map_calls = copyins = 0;
	error = xg_fd_remote_ioctl(XG_FD_INST_MINOR(INST, 3), cmd, (uintptr_t)arg);
	CHECK(locked == 0 && allocs == 0);
	CHECK(own.f_count == 1 && own2.f_count == 1 && foreign.f_count == 1);
	return error;
}

int
main(void)
{
	const unsigned long small = CMD(IOC_IN | IOC_OUT, 'd', 0x46, 16), big = CMD(IOC_IN | IOC_OUT, 'd', 0x47, 1024);
	const unsigned long map = CMD(IOC_IN | IOC_OUT, 'N', 1, 16);
	int arg[256] = { 41 };

	xg_fd_map_ioctl = map_ioctl;

	/* the opener reaches its own file, a second process is refused before anything is copied */
	open_as(ATTACKER, &own);
	CHECK(remote(ATTACKER, small, arg) == 0 && own.calls == 1 && arg[0] == 42);
	CHECK(remote(ATTACKER, big, arg) == 0 && own.calls == 1 && arg[0] == 43);
	CHECK(remote(ATTACKER, map, arg) == 0 && map_calls == 1 && own.calls == 1);
	CHECK(remote(VICTIM, small, arg) == EBADF && copyins == 0 && own.calls == 0);

	/* the instance is closed and opened again by another process while the copyin sleeps */
	const unsigned long cmds[] = { small, big, map };
	for (unsigned long cmd : cmds) {
		open_as(ATTACKER, &own);
		while_asleep = close_then_victim_opens;
		CHECK(remote(ATTACKER, cmd, arg) == EBADF);
		CHECK(copyins == 1 && foreign.calls == 0 && map_calls == 0 && own.calls == 0);
	}
	CHECK(arg[0] == 43);	/* and nothing was copied back */

	/* closed only: an error, no file */
	open_as(ATTACKER, &own);
	while_asleep = node_close;
	CHECK(remote(ATTACKER, small, arg) != 0 && own.calls == 0);

	/* closed and opened again by the same process: the number means its new file, as for a call made a moment later */
	open_as(ATTACKER, &own);
	while_asleep = close_then_reopen;
	CHECK(remote(ATTACKER, small, arg) == 0 && own.calls == 0 && own2.calls == 1);
	while_asleep = nullptr;

	/* ioctl(2) on the node: a child with an inherited descriptor is not the opener and still gets through */
	open_as(ATTACKER, &own);
	pid = CHILD;
	own.calls = 0;
	CHECK(xg_fd_d_ioctl(xg_fd_makedev(24, XG_FD_INST_MINOR(INST, 3)), small, (caddr_t)arg, 0, nullptr) == 0);
	CHECK(own.calls == 1 && own.f_count == 1);

	/* numbers outside the table and minors without an instance */
	CHECK(xg_fd_remote_ioctl(3, small, (uintptr_t)arg) == EBADF);
	CHECK(xg_fd_remote_ioctl(-1, small, (uintptr_t)arg) == EBADF);
	CHECK(xg_fd_remote_ioctl(XG_FD_INST_MINOR(XG_FD_NINST - 1, 3), small, (uintptr_t)arg) == EBADF);
	return bad;
}
