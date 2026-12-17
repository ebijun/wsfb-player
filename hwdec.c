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
#include <signal.h>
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
	volatile sig_atomic_t *quit;
} HW;

/* an opaque black full-screen layer below the video (letterbox bars) */
typedef struct {
	DISPMANX_DISPLAY_HANDLE_T display;
	DISPMANX_RESOURCE_HANDLE_T res;
	DISPMANX_ELEMENT_HANDLE_T elem;
	int active;
} BG;

#define LAYER_VIDEO	1
#define LAYER_BLACK	-1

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

/*
 * The video layer only covers the picture: outside it the layers below
 * (the X desktop or the text console) would show through.  Put a black
 * layer under the video, like the black bars of the software path.
 */
static void
bg_create(BG *bg)
{
	VC_RECT_T src, dst, px;
	VC_DISPMANX_ALPHA_T alpha;
	DISPMANX_UPDATE_HANDLE_T up;
	uint32_t w, h, img, black = 0;

	memset(bg, 0, sizeof(*bg));
	if (graphics_get_display_size(0, &w, &h) < 0)
		goto fail;
	bg->display = vc_dispmanx_display_open(0);
	if (bg->display == DISPMANX_NO_HANDLE)
		goto fail;
	bg->res = vc_dispmanx_resource_create(VC_IMAGE_RGBA32, 1, 1, &img);
	if (bg->res == DISPMANX_NO_HANDLE)
		goto fail;
	vc_dispmanx_rect_set(&px, 0, 0, 1, 1);
	vc_dispmanx_resource_write_data(bg->res, VC_IMAGE_RGBA32, 4, &black, &px);
	vc_dispmanx_rect_set(&src, 0, 0, 1 << 16, 1 << 16);
	vc_dispmanx_rect_set(&dst, 0, 0, w, h);
	memset(&alpha, 0, sizeof(alpha));
	alpha.flags = DISPMANX_FLAGS_ALPHA_FIXED_ALL_PIXELS;
	alpha.opacity = 255;
	up = vc_dispmanx_update_start(0);
	bg->elem = vc_dispmanx_element_add(up, bg->display, LAYER_BLACK, &dst,
	    bg->res, &src, DISPMANX_PROTECTION_NONE, &alpha, NULL,
	    DISPMANX_NO_ROTATE);
	vc_dispmanx_update_submit_sync(up);
	if (bg->elem != DISPMANX_NO_HANDLE) {
		bg->active = 1;
		return;
	}
fail:
	fprintf(stderr, "hwdec: could not create the black background "
	    "(the bars show what is below the video)\n");
}

static void
bg_destroy(BG *bg)
{
	DISPMANX_UPDATE_HANDLE_T up;

	if (bg->active) {
		up = vc_dispmanx_update_start(0);
		vc_dispmanx_element_remove(up, bg->elem);
		vc_dispmanx_update_submit_sync(up);
		bg->active = 0;
	}
	if (bg->res != 0 && bg->res != DISPMANX_NO_HANDLE)
		vc_dispmanx_resource_delete(bg->res);
	if (bg->display != 0 && bg->display != DISPMANX_NO_HANDLE)
		vc_dispmanx_display_close(bg->display);
	memset(bg, 0, sizeof(*bg));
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
	    OMX_DISPLAY_SET_MODE | OMX_DISPLAY_SET_LAYER);
	dr.fullscreen = OMX_TRUE;
	dr.layer = LAYER_VIDEO;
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
 * If the decoder stops answering, OpenMAX calls wait for ever: the teardown
 * (ilclient_flush_tunnels sat in ilclient_wait_for_event after a stall of
 * 2 min) and also OMX_EmptyThisBuffer() itself (seen with a 1080p60 video:
 * ilcs_pass_buffer waited for the answer of the GPU for 13 minutes).  A
 * script that plays a list of files would stop there.  An alarm watches the
 * whole run; the limit is re-armed whenever something has moved.  When it
 * expires the process exits and the kernel closes the vchiq services, which
 * releases the GPU components.
 */
#define SETUP_SECONDS 30	/* creating the components */
#define PROGRESS_SECONDS 20	/* between two packets of the video */
#define TEARDOWN_SECONDS 20	/* flushing and destroying the components */

static volatile sig_atomic_t wd_phase;

static void
watchdog_timeout(int sig)
{
	static const char setup[] =
	    "hwdec: the decoder does not answer; giving up (setup timeout)\n";
	static const char play[] =
	    "hwdec: the decoder does not answer; giving up (playback timeout)\n";
	static const char down[] =
	    "hwdec: the decoder does not answer; giving up (teardown timeout)\n";

	(void)sig;
	if (wd_phase == 0)
		(void)write(STDERR_FILENO, setup, sizeof(setup) - 1);
	else if (wd_phase == 1)
		(void)write(STDERR_FILENO, play, sizeof(play) - 1);
	else
		(void)write(STDERR_FILENO, down, sizeof(down) - 1);
	_exit(3);
}

/* phase: 0 setup, 1 playback, 2 teardown */
static void
watchdog_arm(int phase)
{
	static const unsigned int seconds[] =
	    { SETUP_SECONDS, PROGRESS_SECONDS, TEARDOWN_SECONDS };

	wd_phase = phase;
	signal(SIGALRM, watchdog_timeout);
	alarm(seconds[phase]);
}

static void
watchdog_off(void)
{
	alarm(0);
	signal(SIGALRM, SIG_DFL);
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

/* returns -1 on error, else the number of packets sent */
static int
feed_packet(HW *h, AVPacket *p, AVRational tb, long *npackets)
{
	int64_t ts = p->pts != AV_NOPTS_VALUE ? p->pts : p->dts;
	int64_t us = -1;
	int r;

	if (ts != AV_NOPTS_VALUE)
		us = av_rescale_q(ts, tb, (AVRational){1, 1000000});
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
	BG bg;
	int status = -1;		/* result for hwdec_play() */
	int ready = 0;			/* the decoder input is enabled */
	int clock_tunnel = 0;		/* the clock tunnel is set up */
	long npackets = 0;
	double t0;

	memset(&h, 0, sizeof(h));
	memset(&bg, 0, sizeof(bg));
	h.quit = quit;
	h.first = 1;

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

	watchdog_arm(0);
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
	if (!stretch)
		bg_create(&bg);
	ilclient_change_component_state(h.decode, OMX_StateExecuting);

	/* from here on a picture may be on the screen */
	status = 0;
	t0 = now_sec();
	watchdog_arm(1);

	while (!*quit && av_read_frame(fmt, pkt) >= 0) {
		alarm(PROGRESS_SECONDS);
		if (pkt->stream_index == stream_index &&
		    av_bsf_send_packet(bsf, pkt) == 0) {
			while (av_bsf_receive_packet(bsf, out) == 0) {
				int r = feed_packet(&h, out, st->time_base,
				    &npackets);

				av_packet_unref(out);
				alarm(PROGRESS_SECONDS);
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

	watchdog_arm(2);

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
	printf("Packets Sent    : %ld\n", npackets);
	printf("Total Elapsed   : %.2f sec\n", now_sec() - t0);

	/* the renderer must be flushed so that the decoder can stop */
	if (h.settings_changed)
		ilclient_flush_tunnels(h.tunnel, 0);

fail_omx:
	watchdog_arm(2);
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
	bg_destroy(&bg);
	watchdog_off();

fail_bsf:
	watchdog_off();
	av_packet_free(&pkt);
	av_packet_free(&out);
	av_bsf_free(&bsf);
	return status;
}

#endif /* WSFB_HWDEC */
