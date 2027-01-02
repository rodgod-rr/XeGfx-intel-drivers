/*
 * Which waiting GPU contexts go up a priority band (xkpi/src/i915/intel_guc_submission.c, xg_aging_worker). The GuC's bands
 * are strict, so a request that a higher band keeps out has to go up at some point. By the age of the request alone the
 * wrong ones go up: a program with seconds of its own work queued always has old requests, although the GPU serves it all
 * the time. Five Vision programs went over every ordinary app that way, and each frame of those waited the full 2 s until it
 * went up as well (G15, 2026-12-26: 2050 ms a picture; 5.7 ms at the priority above). So what counts is how long the
 * context has been without service: no request finished, no GPU time added, and not on the GPU now.
 * Plain C: included by the shim's XNU side, by the i915 overlay and by tools/tests/test_xg_aging.sh.
 */
#ifndef _XG_AGING_H_
#define _XG_AGING_H_
#ifdef __cplusplus
extern "C" {
#endif

/* debug.xegfx_aging (on by default; 0 = off): time without service; 0 = the age of the request, as before */
extern int xg_aging_fair;
/* requests that went up a band, and looks at an old request whose context was being served and stayed where it was */
extern unsigned long long xg_aging_raised, xg_aging_spared;

/* what the last look saw of a context; the look is every XG_AGING_PERIOD */
struct xg_aging_seen {
	unsigned long long ctx, seqno;	/* the context's timeline and its first unfinished request */
	unsigned int ran;		/* its GPU time, as saved when it last left the GPU */
	unsigned long since;		/* without service since (jiffies) */
	unsigned long looked;
};

/* the time (jiffies) since which the context has had no service */
static inline unsigned long
xg_aging_since(struct xg_aging_seen *s, unsigned long long ctx, unsigned long long seqno, unsigned int ran, int on_gpu,
    unsigned long emitted, unsigned long now)
{
	if (s->ctx != ctx)
		s->since = emitted;	/* new here: nothing known but the request's age */
	else if (on_gpu)
		s->since = now;
	else if (s->seqno != seqno || s->ran != ran)
		/* served since the last look; a request that came after that look has only waited since it came */
		s->since = (long)(emitted - s->looked) > 0 ? emitted : now;
	s->ctx = ctx;
	s->seqno = seqno;
	s->ran = ran;
	s->looked = now;
	return (s->since);
}

#ifdef __cplusplus
}
#endif
#endif
