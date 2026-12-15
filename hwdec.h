/*-
 * Copyright (c) 2026 Jun Ebihara <jun@NetBSD.org>
 * All rights reserved.
 *
 * See hwdec.c for the license.
 */

#ifndef WSFB_HWDEC_H
#define WSFB_HWDEC_H

#include <signal.h>
#include <libavformat/avformat.h>

/*
 * Hardware H.264 decoding and display on the Raspberry Pi VideoCore GPU
 * (OpenMAX IL: video_decode -> video_scheduler -> video_render), using
 * the raspberrypi-userland package.  The picture is shown on a dispmanx
 * layer above the console: the wscons frame buffer is not touched.
 *
 * Built only when raspberrypi-userland is found by the Makefile
 * (-DWSFB_HWDEC); otherwise these are stubs that report "not available".
 */

/* 1 if this build has it and the GPU can decode this stream */
int hwdec_supported(const AVCodecParameters *par);

/*
 * Play the video stream of an opened file.
 *   0   played to the end (or until *quit became set)
 *  -1   could not start, nothing was shown: the caller may fall back
 *  -2   failed during playback
 * stretch: fill the whole screen instead of keeping the aspect ratio.
 */
int hwdec_play(AVFormatContext *fmt, int stream_index, int stretch,
    volatile sig_atomic_t *quit);

#endif
