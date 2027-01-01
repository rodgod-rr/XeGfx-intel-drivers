// SPDX-License-Identifier: MIT
/*
 * xgbox <folder>: writes the flight recorder's samples (debug.xegfx_box, boot-arg xegfxbox) to box-1.txt and box-2.txt, in
 * turns, every second and down to the disk. g15/guarda.sh starts it as root. What it is for: a Mac that freezes without a
 * panic (issue 23). The last lines say what was going on, and where they end says who froze:
 *   they go on until the power was cut      programs still ran: only the picture or the keyboard was gone
 *   they end, a panic report about a minute later names the recorder      the kernel lived, programs did not
 *   they end, and no report                 no processor took a timer any more
 * It tells the kernel what it is about to do and says goodbye when it ends, so an ordinary stop is no freeze.
 */
#include <errno.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/sysctl.h>
#include <time.h>
#include <unistd.h>
#include "xg_box.h"

#define BOX_FILE	(4u << 20)	/* about 45 minutes */
#define BOX_TEXT	(128u * XG_BOX_LINE)
#define NODE		"debug.xegfx_box"

static volatile sig_atomic_t over;
static char text[BOX_TEXT + 1], out[BOX_TEXT + 512];

static void stop(int s) { (void)s; over = 1; }
static int tell(int what) { return sysctlbyname(NODE, NULL, NULL, &what, sizeof what); }

/* the hour and the memory, for the reader to find the moment */
static size_t
mark(char *b, size_t n)
{
	struct vm_statistics64 v;
	mach_msg_type_number_t c = HOST_VM_INFO64_COUNT;
	struct xsw_usage sw = { 0 };
	size_t l = sizeof sw;
	double load = 0;
	char at[32];
	time_t t = time(NULL);
	struct tm tm;

	memset(&v, 0, sizeof v);
	(void)host_statistics64(mach_host_self(), HOST_VM_INFO64, (host_info64_t)&v, &c);
	(void)sysctlbyname("vm.swapusage", &sw, &l, NULL, 0);
	(void)getloadavg(&load, 1);
	strftime(at, sizeof at, "%Y-%m-%d %H:%M:%S", localtime_r(&t, &tm));
	return (size_t)snprintf(b, n, "== %s load %.1f free %llu MB compressed %llu MB swap %llu MB\n", at, load,
	    (unsigned long long)v.free_count * vm_page_size >> 20, (unsigned long long)v.compressor_page_count * vm_page_size >> 20,
	    (unsigned long long)sw.xsu_used >> 20);
}

/* the lines after number *last, which moves on; what was lost between two looks is said */
static size_t
fresh(const char *from, char *to, size_t n, unsigned long long *last)
{
	size_t at = 0;

	for (const char *e; *from == '#' && (e = strchr(from, '\n')) != NULL; from = e + 1) {
		const unsigned long long seq = strtoull(from + 1, NULL, 10);
		const size_t l = (size_t)(e + 1 - from);

		if (seq <= *last)
			continue;
		if (*last && seq > *last + 1 && at + 64 < n)
			at += (size_t)snprintf(to + at, n - at, "== %llu samples missing\n", seq - *last - 1);
		if (at + l >= n)
			break;
		memcpy(to + at, from, l);
		at += l;
		*last = seq;
	}
	to[at] = 0;
	return at;
}

#ifndef XGBOX_TEST
static int
begin(const char *dir, int which)
{
	char p[1024];

	snprintf(p, sizeof p, "%s/box-%d.txt", dir, which + 1);
	return open(p, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
}

int
main(int argc, char **argv)
{
	unsigned long long last = 0;
	size_t size = 0;
	int which = 0, fd, secs = 0, bad = 0;

	if (argc != 2)
		return fprintf(stderr, "usage: xgbox <folder>\n"), 2;
	signal(SIGTERM, stop);
	signal(SIGINT, stop);
	signal(SIGHUP, SIG_IGN);
	if ((fd = begin(argv[1], which)) < 0)
		return perror("xgbox: file"), 1;
	(void)setpriority(PRIO_PROCESS, 0, -20);
	(void)mlock(text, sizeof text);
	(void)mlock(out, sizeof out);
	while (!over) {
		size_t l = sizeof text - 1, n = 0;
		struct timespec w = { 1, 0 };

		if (tell(1) != 0)
			return perror("xgbox: " NODE), 1;	/* no xegfxbox, or not root */
		if (sysctlbyname(NODE, text, &l, NULL, 0) != 0)
			l = 0;
		text[l] = 0;
		if (secs++ % 10 == 0)
			n = mark(out, sizeof out);
		n += fresh(text, out + n, sizeof out - n, &last);
		if (size + n > BOX_FILE) {
			const int next = begin(argv[1], which ^ 1);

			if (next >= 0) {
				close(fd);
				fd = next;
				which ^= 1;
				size = 0;
			}
		}
		if (write(fd, out, n) == (ssize_t)n) {
			size += n;
			bad = 0;
		} else if (bad++ == 0)
			perror("xgbox: write");
		if (fcntl(fd, F_FULLFSYNC) != 0)
			(void)fsync(fd);
		if (tell(2) == 0 && !over)
			nanosleep(&w, NULL);
	}
	(void)tell(0);
	close(fd);
	return 0;
}
#endif
