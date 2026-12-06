/*
 * failshim.c: make one FFmpeg allocation fail inside wsfb-player to test its
 * error paths (see eval/TEST-null-checks.md).
 *
 *   cc -shared -fPIC -o /tmp/failshim.so eval/failshim.c
 *   sudo env LD_PRELOAD=/tmp/failshim.so WSFB_FAIL=packet ./wsfb-player video.mp4
 *
 * WSFB_FAIL is one of: ctx params scaler packet frame
 *
 * The libraries call these functions internally too, so a failure is only
 * armed after the point where wsfb-player starts calling them itself:
 *   ctx, params, scaler : after avformat_find_stream_info() returned
 *   packet, frame       : after the program's sws_getContext() returned
 *                         (avformat_find_stream_info() calls avcodec_open2()
 *                         internally and libswscale calls av_frame_alloc()
 *                         internally; those calls do not count)
 * No FFmpeg headers are needed; the prototypes below are ABI compatible.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int armed_info;	/* avformat_find_stream_info() has returned */
static int armed_open;	/* the program's avcodec_open2() has returned */
static int armed_sws;	/* the program's sws_getContext() has returned */

static int want(const char *what, int armed) {
	const char *w = getenv("WSFB_FAIL");

	if (!armed || w == NULL || strcmp(w, what) != 0)
		return 0;
	fprintf(stderr, "[failshim] failing %s\n", what);
	return 1;
}

int avformat_find_stream_info(void *ic, void **options) {
	int (*real)(void *, void **) = dlsym(RTLD_NEXT, "avformat_find_stream_info");
	int ret = real(ic, options);

	armed_info = 1;
	return ret;
}

int avcodec_open2(void *avctx, const void *codec, void **options) {
	int (*real)(void *, const void *, void **) = dlsym(RTLD_NEXT, "avcodec_open2");
	int ret = real(avctx, codec, options);

	/*
	 * avformat_find_stream_info() calls avcodec_open2() internally for
	 * every stream; only the call made after it returned is the program's.
	 */
	if (armed_info)
		armed_open = 1;
	return ret;
}

void *avcodec_alloc_context3(const void *codec) {
	void *(*real)(const void *) = dlsym(RTLD_NEXT, "avcodec_alloc_context3");

	if (want("ctx", armed_info))
		return NULL;
	return real(codec);
}

int avcodec_parameters_to_context(void *codec, const void *par) {
	int (*real)(void *, const void *) = dlsym(RTLD_NEXT, "avcodec_parameters_to_context");

	if (want("params", armed_info))
		return -ENOMEM;		/* AVERROR(ENOMEM) */
	return real(codec, par);
}

void *sws_getContext(int sw, int sh, int sf, int dw, int dh, int df,
		     int flags, void *sf_, void *df_, const double *param) {
	void *(*real)(int, int, int, int, int, int, int, void *, void *, const double *) =
	    dlsym(RTLD_NEXT, "sws_getContext");

	void *ret;

	if (want("scaler", armed_info))
		return NULL;
	ret = real(sw, sh, sf, dw, dh, df, flags, sf_, df_, param);
	/* libswscale allocates frames internally; only later calls are the program's */
	if (ret != NULL && armed_open)
		armed_sws = 1;
	return ret;
}

void *av_packet_alloc(void) {
	void *(*real)(void) = dlsym(RTLD_NEXT, "av_packet_alloc");

	if (want("packet", armed_sws))
		return NULL;
	return real();
}

void *av_frame_alloc(void) {
	void *(*real)(void) = dlsym(RTLD_NEXT, "av_frame_alloc");

	if (want("frame", armed_sws))
		return NULL;
	return real();
}
