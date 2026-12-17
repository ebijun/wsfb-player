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
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/endian.h>
#include <time.h>
#include <errno.h>
#include <glob.h>
#include <pwd.h>
#include <sys/wait.h>

#include <dev/wscons/wsconsio.h>

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswscale/swscale.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>

#include "nn_scale.h"
#include "hwdec.h"

static volatile sig_atomic_t g_quit = 0;

typedef struct {
	int fd;
	uint8_t *map;
	size_t map_size;
	struct wsdisplay_fbinfo fbinfo;
	int stride;
	/*
	 * Another program (e.g. mlterm-wscons) may already draw on this
	 * screen in DUMBFB mode.  Switching to EMUL on exit would make the
	 * kernel redraw its text console and wipe that picture, so in that
	 * case the mode is left alone and the pixels are put back from a copy.
	 */
	uint8_t *saved;
} WSFBContext;

static WSFBContext g_ws = { .fd = -1 };

static void signal_handler(int sig) {
	(void)sig;
	g_quit = 1;
}

static int init_wsfb(WSFBContext *ws) {
	/* WSFB_DEV selects the display device explicitly (e.g. /dev/ttyE1) */
	const char *dev = getenv("WSFB_DEV");

	if (dev != NULL && *dev != '\0') {
		ws->fd = open(dev, O_RDWR);
		if (ws->fd < 0) {
			fprintf(stderr, "Failed to open %s (WSFB_DEV): %s\n",
			    dev, strerror(errno));
			return -1;
		}
	} else {
		ws->fd = open("/dev/ttyE0", O_RDWR);
		if (ws->fd < 0) {
			ws->fd = open("/dev/fb0", O_RDWR);
		}
		if (ws->fd < 0) {
			perror("Failed to open /dev/ttyE0 or /dev/fb0");
			return -1;
		}
	}

	if (ioctl(ws->fd, WSDISPLAYIO_GINFO, &ws->fbinfo) < 0) {
		perror("ioctl WSDISPLAYIO_GINFO failed");
		close(ws->fd);
		return -1;
	}

	/* ハードウェアのラインバイト数 (stride) を取得。未対応時は画面幅 * Bpp で計算 */
	int linebytes = 0;
	if (ioctl(ws->fd, WSDISPLAYIO_LINEBYTES, &linebytes) >= 0 && linebytes > 0) {
		ws->stride = linebytes;
	} else {
		int bytes_per_pixel = ws->fbinfo.depth / 8;
		if (bytes_per_pixel <= 0) bytes_per_pixel = 4;
		ws->stride = ws->fbinfo.width * bytes_per_pixel;
	}

	/*
	 * Frames are always converted to a 4 byte/pixel format (BGR0, RGB0
	 * or 0RGB) and written with the framebuffer stride.  On any other
	 * depth, or if a line is too short for 4 bytes/pixel, sws_scale()
	 * would write past the end of the mapped framebuffer.  Check this
	 * before touching the display mode.
	 */
	if (ws->fbinfo.depth != 32 ||
	    (long)ws->stride < (long)ws->fbinfo.width * 4) {
		fprintf(stderr,
		    "Unsupported framebuffer: %ux%u, depth %u bpp, stride %d "
		    "bytes (only 32 bpp is supported)\n",
		    (unsigned)ws->fbinfo.width, (unsigned)ws->fbinfo.height,
		    (unsigned)ws->fbinfo.depth, ws->stride);
		close(ws->fd);
		ws->fd = -1;
		return -1;
	}

	int mode = WSDISPLAYIO_MODE_EMUL;
	int was_dumbfb = 0;

	if (ioctl(ws->fd, WSDISPLAYIO_GMODE, &mode) >= 0 &&
	    mode == WSDISPLAYIO_MODE_DUMBFB)
		was_dumbfb = 1;

	ws->map_size = (size_t)ws->stride * ws->fbinfo.height;
	if (was_dumbfb) {
		/* keep a copy of the picture that is on the screen now */
		ws->saved = malloc(ws->map_size);
		if (ws->saved == NULL) {
			fprintf(stderr, "Warning: not enough memory to keep the "
			    "current screen, it will not be restored\n");
			was_dumbfb = 0;
		}
	}

	if (!was_dumbfb) {
		mode = WSDISPLAYIO_MODE_DUMBFB;
		if (ioctl(ws->fd, WSDISPLAYIO_SMODE, &mode) < 0) {
			perror("ioctl WSDISPLAYIO_SMODE failed");
			close(ws->fd);
			ws->fd = -1;
			return -1;
		}
	}

	ws->map = mmap(NULL, ws->map_size, PROT_READ | PROT_WRITE, MAP_SHARED, ws->fd, 0);
	if (ws->map == MAP_FAILED) {
		perror("mmap failed");
		if (!was_dumbfb) {
			mode = WSDISPLAYIO_MODE_EMUL;
			ioctl(ws->fd, WSDISPLAYIO_SMODE, &mode);
		}
		free(ws->saved);
		ws->saved = NULL;
		close(ws->fd);
		ws->fd = -1;
		return -1;
	}

	if (was_dumbfb) {
		memcpy(ws->saved, ws->map, ws->map_size);
		printf("The screen is already in DUMBFB mode (another program draws on it): "
		    "it is restored on exit\n");
	}

	return 0;
}

/*
 * X does not know that the framebuffer was written behind its back and
 * only repaints damaged regions, so the desktop stays black after exit.
 * Detect a running X server through its lock file (/tmp/.X<n>-lock) and
 * ask it to repaint everything with xrefresh(1).
 * Returns the display number and stores the server PID, or returns -1
 * if no X server is running.
 */
static int find_x_display(long *xpid) {
	glob_t g;
	int found = -1;

	if (glob("/tmp/.X*-lock", 0, NULL, &g) != 0)
		return -1;
	for (size_t i = 0; i < g.gl_pathc && found < 0; i++) {
		int num = -1;
		long pid = 0;
		const char *base = strrchr(g.gl_pathv[i], '/');
		FILE *fp;

		if (base == NULL || sscanf(base, "/.X%d-lock", &num) != 1)
			continue;
		fp = fopen(g.gl_pathv[i], "r");
		if (fp == NULL)
			continue;
		if (fscanf(fp, "%ld", &pid) == 1 && pid > 0 &&
		    (kill((pid_t)pid, 0) == 0 || errno == EPERM)) {
			found = num;
			*xpid = pid;
		}
		fclose(fp);
	}
	globfree(&g);
	return found;
}

/*
 * Find the authority file the X server was started with ("-auth <file>"
 * on its command line, e.g. /home/user/.serverauth.1234).  This works no
 * matter which user runs the player, including root without sudo.
 */
static int find_x_authority(long xpid, char *buf, size_t len) {
	char cmd[64], line[2048];
	FILE *fp;
	char *p;
	size_t n;

	snprintf(cmd, sizeof(cmd), "ps -ww -o args= -p %ld 2>/dev/null", xpid);
	fp = popen(cmd, "r");
	if (fp == NULL)
		return -1;
	line[0] = '\0';
	if (fgets(line, sizeof(line), fp) == NULL)
		line[0] = '\0';
	pclose(fp);

	p = strstr(line, " -auth ");
	if (p == NULL)
		return -1;
	p += strlen(" -auth ");
	n = strcspn(p, " \t\r\n");
	if (n == 0 || n >= len)
		return -1;
	memcpy(buf, p, n);
	buf[n] = '\0';
	return 0;
}

static int env_int(const char *name, int def) {
	const char *v = getenv(name);

	return (v != NULL && *v != '\0') ? atoi(v) : def;
}

/* Run xrefresh(1) once; returns 0 on success. */
static int run_xrefresh(int num, const char *xauth) {
	static const char *const cmds[] = {
		"/usr/X11R7/bin/xrefresh", "/usr/pkg/bin/xrefresh",
		"/usr/X11R6/bin/xrefresh", "/usr/bin/xrefresh", NULL
	};
	int status = 0;
	pid_t pid = fork();

	if (pid < 0) {
		perror("fork");
		return -1;
	}
	if (pid == 0) {
		char disp[32];

		if (getenv("DISPLAY") == NULL) {
			snprintf(disp, sizeof(disp), ":%d", num);
			setenv("DISPLAY", disp, 1);
		}
		if (xauth != NULL)
			setenv("XAUTHORITY", xauth, 1);
		/* keep xrefresh quiet; failures are reported by the parent */
		if (freopen("/dev/null", "w", stderr) == NULL)
			_exit(126);
		for (int i = 0; cmds[i] != NULL; i++)
			execl(cmds[i], "xrefresh", (char *)NULL);
		_exit(127);
	}
	if (waitpid(pid, &status, 0) != pid)
		return -1;
	return (WIFEXITED(status) && WEXITSTATUS(status) == 0) ? 0 : -1;
}

static void refresh_x(void) {
	long xpid = 0;
	int num = find_x_display(&xpid);
	char xauth[1024];
	int have_auth = 0;
	int delay_ms, count, ok = 1;

	if (num < 0)
		return;

	/* root usually has no X authority of its own: use the server's */
	if (getenv("XAUTHORITY") == NULL) {
		const char *sudo_user = getenv("SUDO_USER");

		if (find_x_authority(xpid, xauth, sizeof(xauth)) == 0) {
			have_auth = 1;
		} else if (sudo_user != NULL && strcmp(sudo_user, "root") != 0) {
			struct passwd *pw = getpwnam(sudo_user);

			if (pw != NULL && pw->pw_dir != NULL) {
				snprintf(xauth, sizeof(xauth),
				    "%s/.Xauthority", pw->pw_dir);
				have_auth = 1;
			}
		}
	}

	/*
	 * Give the display time to settle after leaving DUMBFB mode before
	 * asking X to repaint.  Tunable for testing on slow hardware:
	 *   WSFB_REFRESH_DELAY_MS (default 300), WSFB_REFRESH_COUNT (default 1)
	 */
	delay_ms = env_int("WSFB_REFRESH_DELAY_MS", 300);
	count = env_int("WSFB_REFRESH_COUNT", 1);
	if (count < 1)
		count = 1;

	for (int n = 0; n < count; n++) {
		if (delay_ms > 0)
			usleep((useconds_t)delay_ms * 1000);
		if (run_xrefresh(num, have_auth ? xauth : NULL) != 0) {
			ok = 0;
			break;
		}
	}
	if (ok)
		return;
	fprintf(stderr, "X server is running (display :%d) but the desktop "
	    "could not be repainted automatically.\n"
	    "Run: DISPLAY=:%d XAUTHORITY=%s xrefresh\n", num, num,
	    have_auth ? xauth : "<X authority file, e.g. /home/USER/.Xauthority>");
}

static void cleanup_wsfb(WSFBContext *ws) {
	if (ws->map && ws->map != MAP_FAILED) {
		if (ws->saved != NULL)
			memcpy(ws->map, ws->saved, ws->map_size);
		else
			memset(ws->map, 0, ws->map_size);
		munmap(ws->map, ws->map_size);
		ws->map = NULL;
	}
	if (ws->fd >= 0) {
		/* leave DUMBFB only if this program was the one that entered it */
		if (ws->saved == NULL) {
			int mode = WSDISPLAYIO_MODE_EMUL;
			ioctl(ws->fd, WSDISPLAYIO_SMODE, &mode);
		}
		free(ws->saved);
		ws->saved = NULL;
		close(ws->fd);
		ws->fd = -1;
		refresh_x();
	}
}

static double get_time_sec(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/*
 * Fit a video of vw x vh pixels (sample aspect ratio sar_num:sar_den) into
 * a framebuffer of fbw x fbh pixels keeping the display aspect ratio.
 * The result is centered; the rest of the screen is left for black bars.
 */
static void fit_rect(int fbw, int fbh, int vw, int vh, int sar_num, int sar_den,
		     int *dw, int *dh, int *dx, int *dy) {
	/*
	 * The display aspect ratio is W:H = (vw * sar_num) : (vh * sar_den).
	 * Keep it as a fraction to avoid rounding errors.
	 */
	int64_t W = vw, H = vh;

	if (sar_num > 0 && sar_den > 0) {
		W = (int64_t)vw * sar_num;
		H = (int64_t)vh * sar_den;
	}
	if (W < 1)
		W = 1;
	if (H < 1)
		H = 1;

	if ((int64_t)fbw * H <= (int64_t)fbh * W) {
		/* limited by the width */
		*dw = fbw;
		*dh = (int)((int64_t)fbw * H / W);
	} else {
		/* limited by the height */
		*dh = fbh;
		*dw = (int)((int64_t)fbh * W / H);
	}
	if (*dw < 1) *dw = 1;
	if (*dh < 1) *dh = 1;
	if (*dw > fbw) *dw = fbw;
	if (*dh > fbh) *dh = fbh;
	*dx = (fbw - *dw) / 2;
	*dy = (fbh - *dh) / 2;
}

/* the framebuffer is not ours: the buffer reference must not free it */
static void keep_buffer(void *opaque, uint8_t *data) {
	(void)opaque;
	(void)data;
}

/*
 * Create the scaler.  With threads > 1 libswscale splits the work into
 * horizontal slices run by that many threads (0 = one per CPU); this needs
 * the context to be configured through its options before it is initialized.
 * If that fails, fall back to a plain single-threaded scaler.
 */
static struct SwsContext *create_scaler(int sw, int sh, enum AVPixelFormat sf,
					int dw, int dh, enum AVPixelFormat df, int threads) {
	if (threads != 1) {
		struct SwsContext *c = sws_alloc_context();

		if (c != NULL) {
			av_opt_set_int(c, "srcw", sw, 0);
			av_opt_set_int(c, "srch", sh, 0);
			av_opt_set_int(c, "src_format", sf, 0);
			av_opt_set_int(c, "dstw", dw, 0);
			av_opt_set_int(c, "dsth", dh, 0);
			av_opt_set_int(c, "dst_format", df, 0);
			av_opt_set_int(c, "sws_flags", SWS_POINT, 0);
			av_opt_set_int(c, "threads", threads, 0);
			if (sws_init_context(c, NULL, NULL) >= 0)
				return c;
			sws_freeContext(c);
		}
		fprintf(stderr, "Warning: threaded scaler (%d threads) is not available, "
		    "using one thread\n", threads);
	}
	return sws_getContext(sw, sh, sf, dw, dh, df, SWS_POINT, NULL, NULL, NULL);
}

typedef struct {
	struct SwsContext *sws_ctx;
	uint8_t *dst_data[4];
	int dst_linesize[4];
	int src_width, src_height;
	double frame_delay;
	double start_time;
	int rendered_frames;
	int dropped_frames;
	int processed_frames;
	/* frame dropping policy, see should_drop() */
	double late_threshold;		/* seconds a frame may be late before it is dropped */
	int max_consecutive_drops;	/* 0 disables dropping */
	int consecutive_drops;
	/*
	 * libswscale's slice threading only works through sws_scale_frame():
	 * when set, this frame describes the picture area of the framebuffer
	 * (it does not own the memory) and is used as the destination.
	 */
	AVFrame *dst_frame;
	/*
	 * WSFB_SCALER=1 (default): own nearest-neighbour scaler, used for YUV420P
	 * frames in limited range; other frames still go through libswscale.
	 */
	NNScaler *nn;
	/* time spent in sws_scale(), for WSFB_STATS=1 */
	double t_convert;
} PlayState;

/*
 * Decide whether a decoded frame is dropped instead of being converted and
 * written to the screen.  A frame is dropped when it is later than
 * late_threshold seconds (delay is negative when late).  Decoding still
 * happens for every frame, but skipping the conversion and the framebuffer
 * write lets playback catch up with the clock.  At most
 * max_consecutive_drops frames in a row are dropped so that the picture
 * keeps being updated (the old rule dropped only every second frame, i.e.
 * at most 50 %, which was too little on slow boards).
 */
static int should_drop(double delay, int consecutive_drops,
		       int max_consecutive_drops, double late_threshold) {
	return delay < -late_threshold && consecutive_drops < max_consecutive_drops;
}

/*
 * Receive every frame the decoder has ready and show (or drop) it.
 * Returns 1 when the decoder is fully drained (AVERROR_EOF, only after
 * a NULL packet was sent), 0 when it just needs more input, and -1 on a
 * decoding error or when playback was interrupted.
 */
static int drain_frames(AVCodecContext *codec_ctx, AVFrame *frame, PlayState *ps) {
	int ret;

	while (!g_quit) {
		ret = avcodec_receive_frame(codec_ctx, frame);
		if (ret == AVERROR(EAGAIN))
			return 0;
		if (ret == AVERROR_EOF)
			return 1;
		if (ret < 0)
			return -1;

		ps->processed_frames++;

		double target_time = ps->processed_frames * ps->frame_delay;
		double actual_elapsed = get_time_sec() - ps->start_time;
		double delay = target_time - actual_elapsed;

		if (delay > 0.001) {
			usleep((useconds_t)(delay * 1e6));
		}

		if (should_drop(delay, ps->consecutive_drops,
		    ps->max_consecutive_drops, ps->late_threshold)) {
			ps->dropped_frames++;
			ps->consecutive_drops++;
			continue;
		}
		ps->consecutive_drops = 0;

		double t0 = get_time_sec();

		if (ps->nn != NULL && frame->format == AV_PIX_FMT_YUV420P &&
		    frame->color_range != AVCOL_RANGE_JPEG &&
		    frame->width == ps->src_width && frame->height == ps->src_height)
			nn_scale(ps->nn, (const uint8_t * const *)frame->data,
				 frame->linesize, ps->dst_data[0], ps->dst_linesize[0]);
		else if (ps->dst_frame != NULL) {
			int sret = sws_scale_frame(ps->sws_ctx, ps->dst_frame, frame);

			if (sret < 0) {
				/* do not fail silently: report once, then use sws_scale() */
				fprintf(stderr, "Warning: sws_scale_frame() failed (%d), "
				    "using sws_scale()\n", sret);
				ps->dst_frame = NULL;
			}
		} else
			sws_scale(ps->sws_ctx, (const uint8_t * const *)frame->data,
				  frame->linesize, 0, ps->src_height,
				  ps->dst_data, ps->dst_linesize);

		ps->t_convert += get_time_sec() - t0;
		ps->rendered_frames++;
	}
	return -1;
}

/*
 * WSFB_HWDEC=1: decode H.264 and scale on the Raspberry Pi GPU.  The
 * picture is shown on a dispmanx layer above the console, so the wscons
 * frame buffer is not used at all.  Returns 1 when the file was played
 * (the exit code is in *rc), 0 to continue with the software player.
 */
static int try_hwdec(const char *file, int *rc) {
	AVFormatContext *fc = NULL;
	int vs, played = 0;

	if (avformat_open_input(&fc, file, NULL, NULL) < 0)
		return 0;
	if (avformat_find_stream_info(fc, NULL) < 0 ||
	    (vs = av_find_best_stream(fc, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0)) < 0) {
		avformat_close_input(&fc);
		return 0;
	}
	if (!hwdec_supported(fc->streams[vs]->codecpar)) {
		fprintf(stderr, "Hardware decoding is not available for this "
		    "stream (H.264 8-bit up to 1920x1088 needed): using software\n");
		avformat_close_input(&fc);
		return 0;
	}

	printf("Playing: %s (hardware decoder, %dx%d)\n", file,
	    fc->streams[vs]->codecpar->width, fc->streams[vs]->codecpar->height);
	int r = hwdec_play(fc, vs, env_int("WSFB_STRETCH", 0), &g_quit);
	if (r == 0) {
		*rc = 0;
		played = 1;
	} else if (r == -2) {
		*rc = 1;
		played = 1;
	} else {
		fprintf(stderr, "Hardware decoding could not start: using software\n");
	}
	avformat_close_input(&fc);
	return played;
}

int main(int argc, char **argv) {
	int argi = 1;
	int force = 0;

	if (argc > argi && strcmp(argv[argi], "-f") == 0) {
		force = 1;
		argi++;
	}
	if (argc <= argi) {
		printf("Usage: %s [-f] <input_video_file> [pix_fmt (bgr0|rgb0|0rgb)]\n"
		       "  -f  play even if an X server is running\n"
		       "Environment: WSFB_DEV=<device> (default /dev/ttyE0, then /dev/fb0)\n",
		       argv[0]);
		return 1;
	}

	const char *input_file = argv[argi];
	const char *fmt_str = (argc > argi + 1) ? argv[argi + 1] : "default";

	/* one line at a time, also when stdout is a log file */
	setvbuf(stdout, NULL, _IOLBF, 0);

	signal(SIGINT, signal_handler);
	signal(SIGTERM, signal_handler);

	if (env_int("WSFB_HWDEC", 0) != 0) {
		int hrc = 1;

		if (try_hwdec(input_file, &hrc))
			return hrc;
	}

	/*
	 * X and this player would write the same framebuffer at the same
	 * time, corrupting the video whenever an X client repaints.
	 */
	long xpid = 0;
	int xnum = find_x_display(&xpid);

	if (xnum >= 0) {
		if (!force) {
			fprintf(stderr,
			    "Error: an X server is running (display :%d, pid %ld) "
			    "and shares the framebuffer.\n"
			    "Video would be corrupted whenever X repaints. "
			    "Run from a text console, or use -f to play anyway.\n",
			    xnum, xpid);
			return 1;
		}
		fprintf(stderr, "Warning: an X server is running (display :%d); "
		    "the video may be corrupted by X.\n", xnum);
	}

	if (init_wsfb(&g_ws) < 0) {
		fprintf(stderr, "Failed to initialize NetBSD wsdisplay frame buffer\n");
		return 1;
	}

	AVFormatContext *fmt_ctx = NULL;
	if (avformat_open_input(&fmt_ctx, input_file, NULL, NULL) < 0) {
		fprintf(stderr, "Error: Could not open input file '%s'\n", input_file);
		cleanup_wsfb(&g_ws);
		return 1;
	}

	if (avformat_find_stream_info(fmt_ctx, NULL) < 0) {
		fprintf(stderr, "Error: Could not find stream information\n");
		avformat_close_input(&fmt_ctx);
		cleanup_wsfb(&g_ws);
		return 1;
	}

	int video_stream = -1;
	for (unsigned int i = 0; i < fmt_ctx->nb_streams; i++) {
		if (fmt_ctx->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
			video_stream = i;
			break;
		}
	}

	if (video_stream == -1) {
		fprintf(stderr, "Error: No video stream found in '%s'\n", input_file);
		avformat_close_input(&fmt_ctx);
		cleanup_wsfb(&g_ws);
		return 1;
	}

	AVStream *stream = fmt_ctx->streams[video_stream];
	AVCodecParameters *codecpar = stream->codecpar;
	const AVCodec *codec = avcodec_find_decoder(codecpar->codec_id);
	if (!codec) {
		fprintf(stderr, "Error: Unsupported codec\n");
		avformat_close_input(&fmt_ctx);
		cleanup_wsfb(&g_ws);
		return 1;
	}

	/*
	 * Everything allocated from here on is released at the "out" label,
	 * which also handles the NULL pointers of a partial setup.
	 */
	AVCodecContext *codec_ctx = NULL;
	struct SwsContext *sws_ctx = NULL;
	AVPacket *pkt = NULL;
	AVFrame *frame = NULL;
	AVFrame *dst_frame = NULL;
	NNScaler *nn = NULL;
	int exit_code = 1;

	codec_ctx = avcodec_alloc_context3(codec);
	if (codec_ctx == NULL) {
		fprintf(stderr, "Error: Could not allocate codec context\n");
		goto out;
	}
	if (avcodec_parameters_to_context(codec_ctx, codecpar) < 0) {
		fprintf(stderr, "Error: Could not copy codec parameters\n");
		goto out;
	}

	/*
	 * Decoder threading.  thread_count 0 lets FFmpeg use one thread per
	 * CPU, which also avoids pointless threads on single-core boards
	 * (Raspberry Pi 1 / Zero).
	 *
	 * Do not set AV_CODEC_FLAG_LOW_DELAY by default: FFmpeg then
	 * disables frame threading, leaving only slice threading, which does
	 * little for H.264 streams that are not sliced.  Frame threading
	 * adds a few frames of decode latency, which does not matter for
	 * file playback.
	 *
	 * For benchmarking without rebuilding:
	 *   WSFB_THREADS=<n>      number of decoder threads (0 = auto)
	 *   WSFB_LOW_DELAY=1      set AV_CODEC_FLAG_LOW_DELAY
	 */
	codec_ctx->thread_count = env_int("WSFB_THREADS", 0);
	codec_ctx->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
	if (env_int("WSFB_LOW_DELAY", 0) != 0)
		codec_ctx->flags |= AV_CODEC_FLAG_LOW_DELAY;
	codec_ctx->flags2 |= AV_CODEC_FLAG2_FAST;
	codec_ctx->skip_loop_filter = AVDISCARD_ALL;

	if (avcodec_open2(codec_ctx, codec, NULL) < 0) {
		fprintf(stderr, "Error: Could not open codec\n");
		goto out;
	}

	double frame_delay = 1.0 / 30.0;
	if (stream->r_frame_rate.den > 0 && stream->r_frame_rate.num > 0) {
		frame_delay = av_q2d(av_inv_q(stream->r_frame_rate));
	}

	enum AVPixelFormat dst_pix_fmt;
	if (strcmp(fmt_str, "rgb0") == 0) {
		dst_pix_fmt = AV_PIX_FMT_RGB0;
	} else if (strcmp(fmt_str, "0rgb") == 0) {
		dst_pix_fmt = AV_PIX_FMT_0RGB;
	} else if (strcmp(fmt_str, "bgr0") == 0) {
		dst_pix_fmt = AV_PIX_FMT_BGR0;
	} else {
#if BYTE_ORDER == BIG_ENDIAN
		dst_pix_fmt = AV_PIX_FMT_0RGB;
#else
		dst_pix_fmt = AV_PIX_FMT_BGR0;
#endif
	}

	/*
	 * Keep the aspect ratio: scale to fit and center the picture, with
	 * black bars around it.  WSFB_STRETCH=1 restores the old behavior of
	 * stretching the video to the whole screen.
	 */
	int dst_w = g_ws.fbinfo.width, dst_h = g_ws.fbinfo.height;
	int dst_x = 0, dst_y = 0;

	if (env_int("WSFB_STRETCH", 0) == 0) {
		if (env_int("WSFB_NOSCALE", 0) != 0 &&
		    (unsigned)codecpar->width <= g_ws.fbinfo.width &&
		    (unsigned)codecpar->height <= g_ws.fbinfo.height) {
			/* 1:1, centered: no scaling, far fewer pixels to convert */
			dst_w = codecpar->width;
			dst_h = codecpar->height;
			dst_x = (int)(g_ws.fbinfo.width - dst_w) / 2;
			dst_y = (int)(g_ws.fbinfo.height - dst_h) / 2;
		} else {
			fit_rect(g_ws.fbinfo.width, g_ws.fbinfo.height,
			    codecpar->width, codecpar->height,
			    codecpar->sample_aspect_ratio.num,
			    codecpar->sample_aspect_ratio.den,
			    &dst_w, &dst_h, &dst_x, &dst_y);
		}
		/* the bars are never written by sws_scale(): clear them once */
		memset(g_ws.map, 0, g_ws.map_size);
	}

	/*
	 * WSFB_SWS_THREADS: threads for the scaling / colour conversion
	 * (default 2, 0 = one per CPU), used by the own scaler and by
	 * libswscale.  The conversion is the main cost on slow boards.
	 */
	sws_ctx = create_scaler(
		codecpar->width, codecpar->height, codec_ctx->pix_fmt,
		dst_w, dst_h, dst_pix_fmt, env_int("WSFB_SWS_THREADS", 2)
	);
	if (sws_ctx == NULL) {
		fprintf(stderr, "Error: Could not create the scaler "
		    "(%dx%d, pixel format %d -> %dx%d)\n",
		    codecpar->width, codecpar->height, (int)codec_ctx->pix_fmt,
		    dst_w, dst_h);
		goto out;
	}

	pkt = av_packet_alloc();
	frame = av_frame_alloc();
	if (pkt == NULL || frame == NULL) {
		fprintf(stderr, "Error: Out of memory\n");
		goto out;
	}

	PlayState ps = {
		.sws_ctx = sws_ctx,
		.src_width = codecpar->width,
		.src_height = codecpar->height,
		.frame_delay = frame_delay,
		/*
		 * Tunable without rebuilding:
		 *   WSFB_LATE_MS  how late a frame may be before it is dropped (default 66)
		 *   WSFB_MAX_DROP most frames dropped in a row (default 3, 0 = never drop)
		 */
		.late_threshold = env_int("WSFB_LATE_MS", 66) / 1000.0,
		.max_consecutive_drops = env_int("WSFB_MAX_DROP", 3),
	};
	ps.dst_data[0] = g_ws.map + (size_t)dst_y * g_ws.stride + (size_t)dst_x * 4;
	ps.dst_linesize[0] = g_ws.stride;

	if (env_int("WSFB_SWS_THREADS", 2) != 1) {
		dst_frame = av_frame_alloc();
		if (dst_frame == NULL) {
			fprintf(stderr, "Error: Out of memory\n");
			goto out;
		}
		dst_frame->format = dst_pix_fmt;
		dst_frame->width = dst_w;
		dst_frame->height = dst_h;
		dst_frame->data[0] = ps.dst_data[0];
		dst_frame->linesize[0] = ps.dst_linesize[0];
		/*
		 * sws_scale_frame() allocates its own buffer when the frame has no
		 * buffer reference, ignoring data[0]: wrap the picture area of the
		 * framebuffer in a reference that does not free it.
		 */
		dst_frame->buf[0] = av_buffer_create(ps.dst_data[0],
		    (size_t)(dst_h - 1) * (size_t)g_ws.stride + (size_t)dst_w * 4,
		    keep_buffer, NULL, 0);
		if (dst_frame->buf[0] == NULL) {
			fprintf(stderr, "Error: Out of memory\n");
			goto out;
		}
		ps.dst_frame = dst_frame;
	}

	if (env_int("WSFB_SCALER", 1) != 0) {
		int ro = 0, go = 1, bo = 2;		/* byte positions in memory */

		if (dst_pix_fmt == AV_PIX_FMT_0RGB) {
			ro = 1; go = 2; bo = 3;
		} else if (dst_pix_fmt == AV_PIX_FMT_BGR0) {
			ro = 2; go = 1; bo = 0;
		}
		nn = nn_create(codecpar->width, codecpar->height, dst_w, dst_h,
		    ro, go, bo, env_int("WSFB_SWS_THREADS", 2));
		ps.nn = nn;
		if (nn == NULL)
			fprintf(stderr, "Warning: nearest-neighbour scaler is not "
			    "available, using libswscale\n");
	}

	ps.start_time = get_time_sec();

	printf("Playing: %s (%dx%d, %.2f FPS, stride=%d)\n",
	       input_file, codecpar->width, codecpar->height, 1.0 / frame_delay, g_ws.stride);
	printf("Render: %s threads %d%s\n", ps.nn != NULL ? "own scaler (nn)" : "swscale",
	       env_int("WSFB_SWS_THREADS", 2),
	       (env_int("WSFB_NOSCALE", 0) != 0 && dst_w == codecpar->width) ? ", no scaling (1:1)" : "");
	printf("Display: %dx%d at (%d,%d) on a %ux%u screen\n",
	       dst_w, dst_h, dst_x, dst_y,
	       (unsigned)g_ws.fbinfo.width, (unsigned)g_ws.fbinfo.height);
	printf("Frame drop: late > %d ms, at most %d in a row\n",
	       (int)(ps.late_threshold * 1000.0 + 0.5), ps.max_consecutive_drops);
	printf("Decoder threads: %d (%s)\n", codec_ctx->thread_count,
	       (codec_ctx->active_thread_type == (FF_THREAD_FRAME | FF_THREAD_SLICE)) ? "frame+slice" :
	       (codec_ctx->active_thread_type & FF_THREAD_FRAME) ? "frame" :
	       (codec_ctx->active_thread_type & FF_THREAD_SLICE) ? "slice" : "none");

	while (!g_quit && av_read_frame(fmt_ctx, pkt) >= 0) {
		if (pkt->stream_index == video_stream) {
			int ret;

			/*
			 * If the decoder is full (EAGAIN), show the pending
			 * frames and send the same packet again instead of
			 * dropping it.
			 */
			while ((ret = avcodec_send_packet(codec_ctx, pkt)) == AVERROR(EAGAIN)) {
				if (drain_frames(codec_ctx, frame, &ps) < 0)
					break;
			}
			if (ret == 0)
				drain_frames(codec_ctx, frame, &ps);
		}
		av_packet_unref(pkt);
	}

	/*
	 * End of the file: send a NULL packet and drain the decoder.  With
	 * frame threading it still holds several decoded frames that would
	 * otherwise never be shown.
	 */
	if (!g_quit && avcodec_send_packet(codec_ctx, NULL) >= 0)
		drain_frames(codec_ctx, frame, &ps);

	int rendered_frames = ps.rendered_frames;
	int dropped_frames = ps.dropped_frames;
	int processed_frames = ps.processed_frames;
	double start_time = ps.start_time;

	double total_elapsed = get_time_sec() - start_time;

	printf("\n=== Playback Finished ===\n");
	printf("Total Processed : %d frames\n", processed_frames);
	printf("Rendered Frames : %d frames\n", rendered_frames);
	printf("Dropped Frames  : %d frames\n", dropped_frames);
	printf("Total Elapsed   : %.2f sec\n", total_elapsed);
	if (total_elapsed > 0) {
		printf("Actual Speed    : %.2f FPS\n", rendered_frames / total_elapsed);
	}
	if (env_int("WSFB_STATS", 0) != 0 && rendered_frames > 0) {
		printf("Convert         : %.2f ms/frame (sws_scale)\n",
		       ps.t_convert * 1000.0 / rendered_frames);
	}

	exit_code = 0;

out:
	nn_free(nn);
	av_frame_free(&dst_frame);	/* does not free the framebuffer: no buffer reference */
	sws_freeContext(sws_ctx);
	av_frame_free(&frame);
	av_packet_free(&pkt);
	avcodec_free_context(&codec_ctx);
	avformat_close_input(&fmt_ctx);
	cleanup_wsfb(&g_ws);

	return exit_code;
}
