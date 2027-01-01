/* SPDX-License-Identifier: MIT */
/*
 * The flight recorder (boot-arg xegfxbox), for a Mac that freezes without a panic (issue 23). A freeze never reaches the disk
 * by itself, so the state is sampled ten times a second and a small program (tools/xgbox.c) writes it out every second. Here: the
 * samples, their text and when the program counts as gone. No kernel calls: tools/tests has it.
 */
#ifndef XG_BOX_H
#define XG_BOX_H
#define XG_BOX_RING	256u	/* samples kept: 25 s */
#define XG_BOX_TICK_MS	100u
#define XG_BOX_LIMIT_MS	60000ull	/* the program has not come for this long: nothing in user space runs any more */
#define XG_BOX_LINE	320u	/* the longest line, with its end */

struct xg_box_sample {
	unsigned long long seq, ms;	/* its number from 1, and the uptime */
	unsigned int irqs, handled, submits, resets;	/* totals */
	int users, exec, g2h;		/* runtime references, submissions inside, answers GuC still owes */
	unsigned int mhz;		/* 0: asleep */
	signed char temp;		/* package, C; -1: not known */
	unsigned char hot, awake, down;	/* PROCHOT; the GPU works; it is down for a sleep */
	unsigned long long tsc, pc[5];	/* PC2, PC3, PC6, PC8, PC10 residency counters; all ones: not there */
};

struct xg_box {
	struct xg_box_sample s[XG_BOX_RING];
	unsigned long long n;		/* samples taken */
};

static inline void
xg_box_add(struct xg_box *b, const struct xg_box_sample *s)
{
	struct xg_box_sample *to = &b->s[b->n % XG_BOX_RING];

	*to = *s;
	to->seq = ++b->n;
}

/* sample number seq (from 1), or null when it is not there any more or not yet */
static inline const struct xg_box_sample *
xg_box_get(const struct xg_box *b, unsigned long long seq)
{
	if (seq == 0 || seq > b->n || seq + XG_BOX_RING <= b->n)
		return ((const struct xg_box_sample *)0);
	return (&b->s[(seq - 1) % XG_BOX_RING]);
}

static inline unsigned int
xg_box_part(unsigned long long now, unsigned long long was, unsigned long long of)
{
	if (now == ~0ull || was == ~0ull || of == 0 || now < was)
		return (0);
	now = (now - was) * 100 / of;
	return (now > 100 ? 100 : (unsigned int)now);
}

/* one line. "late" is how long after the sample before it: 100 is in order, much more is a kernel that did not get to run its timers */
#define XG_BOX_FMT "#%llu %llu.%03u late %llu irq +%u/%u sub +%u in %d ref %d %s %u MHz owed %d resets %u cpu %d C%s pc2 %u pc3 %u pc6 %u pc8 %u pc10 %u\n"
#define XG_BOX_ARGS(s, p) (s)->seq, (s)->ms / 1000, (unsigned int)((s)->ms % 1000), (s)->ms - (p)->ms, (s)->irqs - (p)->irqs, \
	(s)->handled - (p)->handled, (s)->submits - (p)->submits, (s)->exec, (s)->users, (s)->down ? "down" : (s)->awake ? "busy" : "idle", \
	(s)->mhz, (s)->g2h, (s)->resets, (s)->temp, (s)->hot ? " HOT" : "", xg_box_part((s)->pc[0], (p)->pc[0], (s)->tsc - (p)->tsc), \
	xg_box_part((s)->pc[1], (p)->pc[1], (s)->tsc - (p)->tsc), xg_box_part((s)->pc[2], (p)->pc[2], (s)->tsc - (p)->tsc), \
	xg_box_part((s)->pc[3], (p)->pc[3], (s)->tsc - (p)->tsc), xg_box_part((s)->pc[4], (p)->pc[4], (s)->tsc - (p)->tsc)

/* beat: when the program last came, 0 = never or it said goodbye. The clock stands still while the Mac sleeps */
static inline int
xg_box_gone(unsigned long long now_ms, unsigned long long beat_ms)
{
	return (beat_ms != 0 && now_ms > beat_ms && now_ms - beat_ms >= XG_BOX_LIMIT_MS);
}
#endif
