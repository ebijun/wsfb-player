/*-
 * Copyright (c) 2026 Jun Ebihara <jun@NetBSD.org>
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR AND CONTRIBUTORS ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED. IN NO EVENT SHALL THE AUTHOR OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 *
 * The OpenMAX IL component setup follows hello_video of the Raspberry Pi
 * userland (Copyright (c) 2012, Broadcom Europe Ltd, BSD 3-clause).
 */

#include "hwdec.h"

#ifndef WSFB_HWDEC

int
hwdec_supported(const AVCodecParameters *par)
{
	(void)par;
	return 0;
}

int
hwdec_play(AVFormatContext *fmt, int stream_index, int stretch,
    volatile sig_atomic_t *quit)
{
	(void)fmt; (void)stream_index; (void)stretch; (void)quit;
	return -1;
}

#else /* WSFB_HWDEC */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <libavcodec/avcodec.h>
#include <libavcodec/bsf.h>
#include <libavutil/mathematics.h>
#include <libavutil/pixfmt.h>

#include "bcm_host.h"
#include "ilclient.h"

#define PORT_DEC_IN	130
#define PORT_DEC_OUT	131
#define PORT_SCHED_IN	10
#define PORT_SCHED_OUT	11
#define PORT_SCHED_CLK	12
#define PORT_CLOCK_OUT	80
#define PORT_RENDER_IN	90

typedef struct {
	ILCLIENT_T *client;
	COMPONENT_T *decode, *scheduler, *render, *clock;
	COMPONENT_T *list[5];
	TUNNEL_T tunnel[4];
	int settings_changed;	/* decoder output known, tunnels set up */
	int first;		/* next buffer is the first one */
	int batch;		/* pack data into full buffers, no timestamps */
	OMX_BUFFERHEADERTYPE *cur;	/* buffer being filled (batch mode) */
	volatile sig_atomic_t *quit;
} HW;

int
hwdec_supported(const AVCodecParameters *par)
{
	if (par->codec_id != AV_CODEC_ID_H264)
		return 0;
	/* the VideoCore decoder handles 8-bit 4:2:0 up to 1920x1088 */
	if (par->format != AV_PIX_FMT_YUV420P && par->format != AV_PIX_FMT_YUVJ420P)
		return 0;
	if (par->width > 1920 || par->height > 1088)
		return 0;
	return 1;
}

static OMX_TICKS
make_ticks(int64_t us)
{
	OMX_TICKS t;

#ifdef OMX_SKIP64BIT
	t.nLowPart = (OMX_U32)((uint64_t)us & 0xffffffffu);
	t.nHighPart = (OMX_U32)((uint64_t)us >> 32);
#else
	t = us;
#endif
	return t;
}

static double
now_sec(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

/* the decoder knows the picture size: connect it to the renderer */
static int
setup_render_tunnels(HW *h)
{
	h->settings_changed = 1;

	if (ilclient_setup_tunnel(h->tunnel, 0, 0) != 0)
		return -1;
	ilclient_change_component_state(h->scheduler, OMX_StateExecuting);
	if (ilclient_setup_tunnel(h->tunnel + 1, 0, 1000) != 0)
		return -1;
	ilclient_change_component_state(h->render, OMX_StateExecuting);
	return 0;
}

/* Keep the aspect ratio (letterbox) or fill the screen. */
static void
set_display_region(HW *h, int stretch)
{
	OMX_CONFIG_DISPLAYREGIONTYPE dr;

	memset(&dr, 0, sizeof(dr));
	dr.nSize = sizeof(dr);
	dr.nVersion.nVersion = OMX_VERSION;
	dr.nPortIndex = PORT_RENDER_IN;
	dr.set = (OMX_DISPLAYSETTYPE)(OMX_DISPLAY_SET_FULLSCREEN |
	    OMX_DISPLAY_SET_MODE);
	dr.fullscreen = OMX_TRUE;
	dr.mode = stretch ? OMX_DISPLAY_MODE_FILL : OMX_DISPLAY_MODE_LETTERBOX;
	if (OMX_SetConfig(ILC_GET_HANDLE(h->render),
	    OMX_IndexConfigDisplayRegion, &dr) != OMX_ErrorNone)
		fprintf(stderr, "hwdec: could not set the display region\n");
}

/*
 * Get a free input buffer of the decoder.  Never block in ilclient: the
 * decoder stops taking data once it has its output port ready but
 * unconnected, so while waiting for a buffer the "port settings changed"
 * event must be looked at, or both sides wait for each other.
 * Returns NULL with *err = 1 when interrupted, -1 on error or stall.
 */
static OMX_BUFFERHEADERTYPE *
get_buffer(HW *h, int *err)
{
	OMX_BUFFERHEADERTYPE *buf;
	double t0 = now_sec();

	*err = 0;
	for (;;) {
		if (!h->settings_changed &&
		    ilclient_remove_event(h->decode, OMX_EventPortSettingsChanged,
		    PORT_DEC_OUT, 0, 0, 1) == 0) {
			if (setup_render_tunnels(h) != 0) {
				*err = -1;
				return NULL;
			}
		}
		buf = ilclient_get_input_buffer(h->decode, PORT_DEC_IN, 0);
		if (buf != NULL)
			return buf;
		if (*h->quit) {
			*err = 1;
			return NULL;
		}
		if (now_sec() - t0 > 5.0) {
			fprintf(stderr, "hwdec: the decoder returns no buffer "
			    "for 5 s (settings_changed=%d): stalled\n",
			    h->settings_changed);
			*err = -1;
			return NULL;
		}
		usleep(1000);
	}
}

/*
 * Send one access unit to the decoder, split into as many OpenMAX
 * buffers as needed.  pts_us < 0: no timestamp.
 */
static int
feed(HW *h, const uint8_t *data, int size, int64_t pts_us)
{
	OMX_U32 flags;

	while (size > 0) {
		OMX_BUFFERHEADERTYPE *buf;
		int n, err;


		buf = get_buffer(h, &err);
		if (buf == NULL)
			return err;

		n = size;
		if ((unsigned)n > buf->nAllocLen)
			n = (int)buf->nAllocLen;
		memcpy(buf->pBuffer, data, (size_t)n);
		buf->nOffset = 0;
		buf->nFilledLen = (OMX_U32)n;
		buf->nTimeStamp = make_ticks(pts_us >= 0 ? pts_us : 0);

		flags = 0;
		if (h->first) {
			flags |= OMX_BUFFERFLAG_STARTTIME;
			h->first = 0;
		} else if (pts_us < 0) {
			flags |= OMX_BUFFERFLAG_TIME_UNKNOWN;
		}
		if (n == size)
			flags |= OMX_BUFFERFLAG_ENDOFFRAME;
		buf->nFlags = flags;

		if (OMX_EmptyThisBuffer(ILC_GET_HANDLE(h->decode), buf) !=
		    OMX_ErrorNone)
			return -1;
		data += n;
		size -= n;
	}
	return 0;
}

/*
 * Batch mode (WSFB_HWDEC_BATCH=1): what hello_video does.  Fill each
 * buffer completely and send it without timestamps, so far fewer
 * messages go to the GPU than with one buffer per frame.
 */
static int
send_batch(HW *h)
{
	OMX_BUFFERHEADERTYPE *buf = h->cur;

	h->cur = NULL;
	buf->nOffset = 0;
	buf->nTimeStamp = make_ticks(0);
	if (h->first) {
		buf->nFlags = OMX_BUFFERFLAG_STARTTIME;
		h->first = 0;
	} else {
		buf->nFlags = OMX_BUFFERFLAG_TIME_UNKNOWN;
	}
	if (OMX_EmptyThisBuffer(ILC_GET_HANDLE(h->decode), buf) != OMX_ErrorNone)
		return -1;
	return 0;
}

static int
feed_batch(HW *h, const uint8_t *data, int size)
{
	while (size > 0) {
		int n, err;

		if (h->cur == NULL) {
			h->cur = get_buffer(h, &err);
			if (h->cur == NULL)
				return err;
			h->cur->nFilledLen = 0;
		}
		n = (int)(h->cur->nAllocLen - h->cur->nFilledLen);
		if (n > size)
			n = size;
		memcpy(h->cur->pBuffer + h->cur->nFilledLen, data, (size_t)n);
		h->cur->nFilledLen += (OMX_U32)n;
		data += n;
		size -= n;
		if (h->cur->nFilledLen == h->cur->nAllocLen &&
		    send_batch(h) != 0)
			return -1;
	}
	return 0;
}

/* returns -1 on error, else the number of packets sent */
static int
feed_packet(HW *h, AVPacket *p, AVRational tb, long *npackets)
{
	int64_t ts = p->pts != AV_NOPTS_VALUE ? p->pts : p->dts;
	int64_t us = -1;
	int r;

	if (ts != AV_NOPTS_VALUE)
		us = av_rescale_q(ts, tb, (AVRational){1, 1000000});
	if (h->batch)
		r = feed_batch(h, p->data, p->size);
	else
		r = feed(h, p->data, p->size, us);
	if (r == 0)
		(*npackets)++;
	return r;
}

int
hwdec_play(AVFormatContext *fmt, int stream_index, int stretch,
    volatile sig_atomic_t *quit)
{
	OMX_TIME_CONFIG_CLOCKSTATETYPE cstate;
	OMX_VIDEO_PARAM_PORTFORMATTYPE format;
	AVStream *st = fmt->streams[stream_index];
	const AVBitStreamFilter *bsf_def;
	AVBSFContext *bsf = NULL;
	AVPacket *pkt = NULL, *out = NULL;
	HW h;
	int status = -1;		/* result for hwdec_play() */
	int ready = 0;			/* the decoder input is enabled */
	int clock_tunnel = 0;		/* the clock tunnel is set up */
	long npackets = 0;
	double t0;

	memset(&h, 0, sizeof(h));
	h.quit = quit;
	h.first = 1;
	h.batch = getenv("WSFB_HWDEC_BATCH") != NULL;

	/*
	 * The decoder wants an Annex B byte stream; mp4 and mkv carry the
	 * length-prefixed form.  The filter converts it and puts the SPS/PPS
	 * in front of every key frame (it passes an Annex B stream through).
	 */
	bsf_def = av_bsf_get_by_name("h264_mp4toannexb");
	if (bsf_def == NULL || av_bsf_alloc(bsf_def, &bsf) < 0) {
		fprintf(stderr, "hwdec: h264_mp4toannexb is not available\n");
		return -1;
	}
	if (avcodec_parameters_copy(bsf->par_in, st->codecpar) < 0)
		goto fail_bsf;
	bsf->time_base_in = st->time_base;
	if (av_bsf_init(bsf) < 0) {
		fprintf(stderr, "hwdec: could not set up h264_mp4toannexb\n");
		goto fail_bsf;
	}
	pkt = av_packet_alloc();
	out = av_packet_alloc();
	if (pkt == NULL || out == NULL)
		goto fail_bsf;

	bcm_host_init();

	if ((h.client = ilclient_init()) == NULL) {
		fprintf(stderr, "hwdec: ilclient_init failed "
		    "(is /dev/vchiq accessible? run as root)\n");
		goto fail_bsf;
	}
	if (OMX_Init() != OMX_ErrorNone) {
		fprintf(stderr, "hwdec: OMX_Init failed\n");
		ilclient_destroy(h.client);
		goto fail_bsf;
	}

	if (ilclient_create_component(h.client, &h.decode, "video_decode",
	    ILCLIENT_DISABLE_ALL_PORTS | ILCLIENT_ENABLE_INPUT_BUFFERS) != 0)
		goto fail_omx;
	h.list[0] = h.decode;
	if (ilclient_create_component(h.client, &h.render, "video_render",
	    ILCLIENT_DISABLE_ALL_PORTS) != 0)
		goto fail_omx;
	h.list[1] = h.render;
	if (ilclient_create_component(h.client, &h.clock, "clock",
	    ILCLIENT_DISABLE_ALL_PORTS) != 0)
		goto fail_omx;
	h.list[2] = h.clock;

	memset(&cstate, 0, sizeof(cstate));
	cstate.nSize = sizeof(cstate);
	cstate.nVersion.nVersion = OMX_VERSION;
	cstate.eState = OMX_TIME_ClockStateWaitingForStartTime;
	cstate.nWaitMask = 1;
	if (OMX_SetParameter(ILC_GET_HANDLE(h.clock),
	    OMX_IndexConfigTimeClockState, &cstate) != OMX_ErrorNone)
		goto fail_omx;

	if (ilclient_create_component(h.client, &h.scheduler, "video_scheduler",
	    ILCLIENT_DISABLE_ALL_PORTS) != 0)
		goto fail_omx;
	h.list[3] = h.scheduler;

	set_tunnel(h.tunnel, h.decode, PORT_DEC_OUT, h.scheduler, PORT_SCHED_IN);
	set_tunnel(h.tunnel + 1, h.scheduler, PORT_SCHED_OUT, h.render,
	    PORT_RENDER_IN);
	set_tunnel(h.tunnel + 2, h.clock, PORT_CLOCK_OUT, h.scheduler,
	    PORT_SCHED_CLK);

	/* the clock tunnel first */
	if (ilclient_setup_tunnel(h.tunnel + 2, 0, 0) != 0)
		goto fail_omx;
	clock_tunnel = 1;
	ilclient_change_component_state(h.clock, OMX_StateExecuting);
	ilclient_change_component_state(h.decode, OMX_StateIdle);

	memset(&format, 0, sizeof(format));
	format.nSize = sizeof(format);
	format.nVersion.nVersion = OMX_VERSION;
	format.nPortIndex = PORT_DEC_IN;
	format.eCompressionFormat = OMX_VIDEO_CodingAVC;
	if (OMX_SetParameter(ILC_GET_HANDLE(h.decode),
	    OMX_IndexParamVideoPortFormat, &format) != OMX_ErrorNone ||
	    ilclient_enable_port_buffers(h.decode, PORT_DEC_IN, NULL, NULL,
	    NULL) != 0)
		goto fail_omx;
	ready = 1;

	set_display_region(&h, stretch);
	ilclient_change_component_state(h.decode, OMX_StateExecuting);

	/* from here on a picture may be on the screen */
	status = 0;
	t0 = now_sec();

	while (!*quit && av_read_frame(fmt, pkt) >= 0) {
		if (pkt->stream_index == stream_index &&
		    av_bsf_send_packet(bsf, pkt) == 0) {
			while (av_bsf_receive_packet(bsf, out) == 0) {
				int r = feed_packet(&h, out, st->time_base,
				    &npackets);

				av_packet_unref(out);
				if (r > 0)
					break;		/* interrupted */
				if (r != 0) {
					fprintf(stderr, "hwdec: error while "
					    "decoding (%d)\n", r);
					status = -2;
					break;
				}
			}
		}
		av_packet_unref(pkt);
		if (status != 0)
			break;
	}

	/* batch mode: the last, partly filled buffer */
	if (h.cur != NULL && send_batch(&h) != 0)
		status = -2;

	/* a very short stream may not have reported its size yet */
	if (status == 0 && !*quit && !h.settings_changed) {
		if (ilclient_wait_for_event(h.decode,
		    OMX_EventPortSettingsChanged, PORT_DEC_OUT, 0, 0, 1,
		    ILCLIENT_EVENT_ERROR | ILCLIENT_PARAMETER_CHANGED,
		    10000) == 0)
			setup_render_tunnels(&h);
	}

	if (h.settings_changed || status != 0 || *quit) {
		int err;
		OMX_BUFFERHEADERTYPE *buf = get_buffer(&h, &err);

		if (buf != NULL) {
			buf->nOffset = 0;
			buf->nFilledLen = 0;
			buf->nFlags = OMX_BUFFERFLAG_TIME_UNKNOWN |
			    OMX_BUFFERFLAG_EOS;
			if (OMX_EmptyThisBuffer(ILC_GET_HANDLE(h.decode), buf)
			    != OMX_ErrorNone)
				fprintf(stderr, "hwdec: could not send EOS\n");
		}
	}

	/* wait until the last frame has been shown, unless interrupted */
	if (h.settings_changed && !*quit && status == 0)
		ilclient_wait_for_event(h.render, OMX_EventBufferFlag,
		    PORT_RENDER_IN, 0, OMX_BUFFERFLAG_EOS, 0,
		    ILCLIENT_BUFFER_FLAG_EOS, -1);

	printf("\n=== Hardware Playback Finished ===\n");
	printf("Feed Mode       : %s\n", h.batch ? "batch (full buffers, no timestamps)" : "one buffer per frame (timestamps)");
	printf("Packets Sent    : %ld\n", npackets);
	printf("Total Elapsed   : %.2f sec\n", now_sec() - t0);

	/*
	 * Playback is over.  Tearing the components down (state transitions,
	 * freeing the handles) races with a worker thread of libvchiq_arm
	 * of the 2017 userland and crashed about once in 13 runs, after the
	 * video had been shown completely.  Closing /dev/vchiq at process
	 * exit makes the GPU release the components and the dispmanx layer
	 * anyway, so leave at once.  WSFB_HWDEC_CLEAN=1 does the orderly
	 * teardown below (for debugging).
	 */
	if (getenv("WSFB_HWDEC_CLEAN") == NULL) {
		fflush(stdout);
		fflush(stderr);
		_exit(status == 0 ? 0 : 1);
	}

	/* the renderer must be flushed so that the decoder can stop */
	if (h.settings_changed)
		ilclient_flush_tunnels(h.tunnel, 0);

fail_omx:
	if (h.settings_changed) {
		ilclient_disable_tunnel(h.tunnel);
		ilclient_disable_tunnel(h.tunnel + 1);
	}
	if (clock_tunnel)
		ilclient_disable_tunnel(h.tunnel + 2);
	if (ready)
		ilclient_disable_port_buffers(h.decode, PORT_DEC_IN, NULL, NULL,
		    NULL);
	ilclient_teardown_tunnels(h.tunnel);
	ilclient_state_transition(h.list, OMX_StateIdle);
	ilclient_state_transition(h.list, OMX_StateLoaded);
	ilclient_cleanup_components(h.list);
	OMX_Deinit();
	ilclient_destroy(h.client);

fail_bsf:
	av_packet_free(&pkt);
	av_packet_free(&out);
	av_bsf_free(&bsf);
	return status;
}

#endif /* WSFB_HWDEC */
