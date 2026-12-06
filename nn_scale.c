#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>

#include "nn_scale.h"

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define SHIFT(off) (24 - 8 * (off))
#else
#define SHIFT(off) (8 * (off))
#endif

#define CLIP_OFF 256
#define CLIP_LEN 1024

struct NNScaler {
	int sw, sh, dw, dh;
	int rs, gs, bs;			/* bit shifts of the colours in a pixel */
	int nthreads;
	int *xmap;			/* destination x -> source x */
	int *ymap;			/* destination y -> source y */
	uint32_t **line;		/* per thread: converted source row */
	uint32_t **wide;		/* per thread: expanded destination row */
	int32_t ty[256], rv[256], gu[256], gv[256], bu[256];
	uint8_t clip[CLIP_LEN];

	/* arguments of the current nn_scale() call */
	const uint8_t *const *data;
	const int *linesize;
	uint8_t *dst;
	int dst_stride;
};

typedef struct {
	NNScaler *s;
	int id, y0, y1;
	pthread_t th;
} Job;

static void convert_row(const NNScaler *s, uint32_t *restrict out, int sy)
{
	/* local copies: the stores to out would otherwise force reloads */
	const uint8_t *restrict Y = s->data[0] + (size_t)sy * s->linesize[0];
	const uint8_t *restrict U = s->data[1] + (size_t)(sy >> 1) * s->linesize[1];
	const uint8_t *restrict V = s->data[2] + (size_t)(sy >> 1) * s->linesize[2];
	const uint8_t *clip = s->clip + CLIP_OFF;
	const int32_t *ty = s->ty, *rvt = s->rv, *gut = s->gu, *gvt = s->gv, *but = s->bu;
	const int rs = s->rs, gs = s->gs, bs = s->bs, sw = s->sw;
	int x;

	for (x = 0; x + 1 < sw; x += 2) {
		int u = U[x >> 1], v = V[x >> 1];
		int r0 = rvt[v], g0 = gut[u] + gvt[v], b0 = but[u];
		int c = ty[Y[x]];
		int c1 = ty[Y[x + 1]];

		out[x] = ((uint32_t)clip[(c + r0) >> 8] << rs) |
		    ((uint32_t)clip[(c + g0) >> 8] << gs) |
		    ((uint32_t)clip[(c + b0) >> 8] << bs);
		out[x + 1] = ((uint32_t)clip[(c1 + r0) >> 8] << rs) |
		    ((uint32_t)clip[(c1 + g0) >> 8] << gs) |
		    ((uint32_t)clip[(c1 + b0) >> 8] << bs);
	}
	if (x < sw) {		/* odd width */
		int u = U[x >> 1], v = V[x >> 1];
		int c = ty[Y[x]];

		out[x] = ((uint32_t)clip[(c + rvt[v]) >> 8] << rs) |
		    ((uint32_t)clip[(c + gut[u] + gvt[v]) >> 8] << gs) |
		    ((uint32_t)clip[(c + but[u]) >> 8] << bs);
	}
}

static void *run_band(void *arg)
{
	Job *j = arg;
	NNScaler *s = j->s;
	uint32_t *line = s->line[j->id];
	uint32_t *wide = s->wide[j->id];	/* one expanded destination row */
	const int *xmap = s->xmap;
	const int dw = s->dw;
	int last = -1, y, x;

	for (y = j->y0; y < j->y1; y++) {
		int sy = s->ymap[y];
		uint32_t *out = (uint32_t *)(void *)(s->dst + (size_t)y * s->dst_stride);

		if (dw == s->sw) {		/* 1:1 horizontally: convert in place */
			convert_row(s, out, sy);
			continue;
		}
		if (sy != last) {
			convert_row(s, line, sy);
			/* expand in cached memory, then copy: the framebuffer is slow */
			for (x = 0; x < dw; x++)
				wide[x] = line[xmap[x]];
			last = sy;
		}
		memcpy(out, wide, sizeof(uint32_t) * (size_t)dw);
	}
	return NULL;
}

NNScaler *nn_create(int sw, int sh, int dw, int dh,
		    int roff, int goff, int boff, int nthreads)
{
	NNScaler *s = calloc(1, sizeof(*s));
	int i;

	if (s == NULL || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0)
		goto fail;
	s->sw = sw; s->sh = sh; s->dw = dw; s->dh = dh;
	s->rs = SHIFT(roff); s->gs = SHIFT(goff); s->bs = SHIFT(boff);

	if (nthreads <= 0) {
		long n = sysconf(_SC_NPROCESSORS_ONLN);
		nthreads = n > 0 ? (int)n : 1;
	}
	if (nthreads > dh)
		nthreads = dh;
	if (nthreads > 64)
		nthreads = 64;
	s->nthreads = nthreads;

	s->xmap = malloc(sizeof(int) * (size_t)dw);
	s->ymap = malloc(sizeof(int) * (size_t)dh);
	s->line = calloc((size_t)nthreads, sizeof(*s->line));
	s->wide = calloc((size_t)nthreads, sizeof(*s->wide));
	if (s->xmap == NULL || s->ymap == NULL || s->line == NULL || s->wide == NULL)
		goto fail;
	for (i = 0; i < nthreads; i++) {
		s->line[i] = malloc(sizeof(uint32_t) * (size_t)sw);
		s->wide[i] = malloc(sizeof(uint32_t) * (size_t)dw);
		if (s->line[i] == NULL || s->wide[i] == NULL)
			goto fail;
	}
	/* pixel centres: source = (dest + 0.5) * src / dst - 0.5, rounded */
	for (i = 0; i < dw; i++)
		s->xmap[i] = (int)(((2LL * i + 1) * sw) / (2LL * dw));
	for (i = 0; i < dh; i++)
		s->ymap[i] = (int)(((2LL * i + 1) * sh) / (2LL * dh));

	for (i = 0; i < 256; i++) {
		s->ty[i] = 298 * (i - 16) + 128;
		s->rv[i] = 409 * (i - 128);
		s->gu[i] = -100 * (i - 128);
		s->gv[i] = -208 * (i - 128);
		s->bu[i] = 516 * (i - 128);
	}
	for (i = 0; i < CLIP_LEN; i++) {
		int v = i - CLIP_OFF;
		s->clip[i] = v < 0 ? 0 : v > 255 ? 255 : (uint8_t)v;
	}
	return s;
fail:
	nn_free(s);
	return NULL;
}

void nn_scale(NNScaler *s, const uint8_t *const data[3], const int linesize[3],
	      uint8_t *dst, int dst_stride)
{
	Job jobs[64];
	int started[64];
	int n = s->nthreads, i;

	s->data = data;
	s->linesize = linesize;
	s->dst = dst;
	s->dst_stride = dst_stride;

	for (i = 0; i < n; i++) {
		jobs[i].s = s;
		jobs[i].id = i;
		jobs[i].y0 = (int)((long long)s->dh * i / n);
		jobs[i].y1 = (int)((long long)s->dh * (i + 1) / n);
	}
	for (i = 1; i < n; i++)
		started[i] = pthread_create(&jobs[i].th, NULL, run_band, &jobs[i]) == 0;
	run_band(&jobs[0]);
	for (i = 1; i < n; i++) {
		if (started[i])
			pthread_join(jobs[i].th, NULL);
		else
			run_band(&jobs[i]);	/* could not start a thread: do it here */
	}
}

void nn_free(NNScaler *s)
{
	int i;

	if (s == NULL)
		return;
	for (i = 0; i < s->nthreads; i++) {
		if (s->line != NULL)
			free(s->line[i]);
		if (s->wide != NULL)
			free(s->wide[i]);
	}
	free(s->line);
	free(s->wide);
	free(s->xmap);
	free(s->ymap);
	free(s);
}
