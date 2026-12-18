# Changes

## 1.3.1 (2026-12-18)

- Hardware decoding: the watchdog now covers the whole run, not only the teardown.  A call
  that never returns (`OMX_EmptyThisBuffer()` waiting for the GPU, seen with a 1080p60 video) ends
  the process after 30 s (setup), 20 s without progress (playback) or 20 s (teardown), with
  exit status 3 and a message `setup timeout`, `playback timeout` or `teardown timeout`.
- Hardware decoding: when the decoder stops answering, the teardown no longer waits for ever.
  It gets 20 seconds and then the process exits (status 3) with a message, so a script that
  plays a list of files goes on to the next file.
- Tested: a 1920x1080, 60 fps, 12 Mbps H.264 video plays to the end 3 times out of 3 with the
  patched `raspberrypi-userland` (nb4); without the patch it crashed or stalled 3 times out of 3.
  The crashes and stalls at 1080p60 were the vchiq mutex bug, not a limit of the decoder.
- stdout is line buffered, so `Playing: ...` appears in a log file while the file is playing.
- The `raspberrypi-userland` bug is reported as NetBSD PR pkg/61202
  (https://gnats.netbsd.org/61202).
- `contrib/pkgsrc-raspberrypi-userland/patch-interface_vchiq__arm_vchiq__lib.c` is now the
  merged file: pkgsrc already has a patch with this name (skrll, 2016), and the file shipped
  in v1.3.0 contained only the new hunk, so copying it over the pkgsrc one would have deleted
  the existing hunk. Use the file from `main`, and read the README there.

## 1.3.0 (2026-12-16)

### Added

- **Hardware H.264 decoding on the Raspberry Pi** (optional): `WSFB_HWDEC=1` decodes and
  scales on the VideoCore GPU through OpenMAX IL (`hwdec.c`, `video_decode` ->
  `video_scheduler` -> `video_render`). The picture is shown on a dispmanx layer above the
  console and the wscons frame buffer is not touched, so X or `mlterm-wscons` can keep
  running (no `-f` needed). On a Raspberry Pi 3 a 1280x720 30 FPS video plays at its frame
  rate with about 0.3 % CPU, where the software path needs all four cores.
  The aspect ratio is kept with a black layer under the video; `WSFB_STRETCH=1` fills the
  screen. H.264 8-bit up to 1920x1088 only: other streams use the software path as before.
  Without `WSFB_HWDEC` nothing changes.
- The Makefile builds it when `misc/raspberrypi-userland` and its `ilclient` sources
  (`/usr/pkg/src/hello_pi/libs/ilclient`) are found; `make WITH_HWDEC=no` turns it off and
  other machines (Wii U, aarch64 without the package) build as before. The build is now
  made of object files.

### Requires a patch to raspberrypi-userland

`raspberrypi-userland-20170109` has a bug that crashed or hung OpenMAX programs in about one
run out of 10-25 on NetBSD: the mutex that guards the free message buffers of
`libvchiq_arm` is never created (a function-local `static` with the same name shadows it),
and NetBSD's `pthread_mutex_lock()` refuses a zero-filled mutex, as Linux does not.
The fix is one line, in `contrib/pkgsrc-raspberrypi-userland/`. With it, 300 runs in a
row were clean. Details and measurements: `eval/TEST-hw-decode.md`.

## 1.2.0 (2026-12-10)

Changes since v1.1.0. Measured results and test procedures are in `eval/`.

### Speed

- A multi-threaded nearest-neighbour scaler (`nn_scale.c`) is used by default for YUV420P
  video. On a Raspberry Pi 3 a 1280x720 video on a 1920x1080 area now converts in
  19.7 ms per frame instead of 94 ms and plays at 30 FPS without dropping frames
  (`eval/TEST-render-speed.md`). It was also checked on the Wii U (big-endian): colours and
  the band split are correct, and it is about twice as fast as libswscale.
  `WSFB_SCALER=0` selects libswscale, `WSFB_SWS_THREADS` the number of threads (default 2).
- With libswscale the framebuffer is wrapped in a buffer reference so that
  `sws_scale_frame()` can use threads; the return value is checked.
- Frame threading of the decoder is no longer turned off by `AV_CODEC_FLAG_LOW_DELAY`
  (6.6 to about 9.7 FPS before the scaler work, `eval/TEST-threading.md`). New:
  `WSFB_THREADS`, `WSFB_LOW_DELAY`.
- Late frames are dropped up to 3 in a row instead of every second frame
  (`WSFB_LATE_MS`, `WSFB_MAX_DROP`).

### Display

- The aspect ratio is kept (sample aspect ratio taken into account), centered, with
  black bars. `WSFB_STRETCH=1` gives the old full-screen stretch. `WSFB_NOSCALE=1` shows
  the video 1:1.
- A screen that is already in DUMBFB mode (for example `mlterm-wscons`) is kept: the
  player saves the picture and writes it back on exit instead of switching to the text
  console.
- A running X server is detected (`/tmp/.X<n>-lock`): the player refuses to start unless
  `-f` is given, and runs `xrefresh` on exit (`WSFB_REFRESH_DELAY_MS`,
  `WSFB_REFRESH_COUNT`). With a compositing window manager the repaint can be partial;
  see the README.
- `WSFB_DEV` selects the display device.

### Fixes

- Frames are no longer written past the end of the framebuffer on a depth other than
  32 bpp (the player exits with an error).
- The decoder is flushed at the end of the stream, so the last frames are shown (302 of 302
  instead of 297 to 300 in the test clip).
- Failed allocations are checked and reported instead of crashing.
- `make` on aarch64 and earmv6hf no longer passes `-mfpu=neon`.

### Added

- `WSFB_STATS=1` prints the time spent in scaling.
- `contrib/play-suspend.sh`: stop a program that draws on the screen (for example
  `mlterm-wscons`) while the video plays, and continue it afterwards.
- `docs/`: slides for the Open Source Conference (Marp and reST); `make slides`.
- `eval/TEST-*.md`: test procedures and results for each change; `eval/failshim.c`
  injects allocation failures.

## 1.1.0

First tagged version (2026-10-19): framebuffer player for NetBSD wsdisplay with FFmpeg 7,
stride from `WSDISPLAYIO_LINEBYTES`, pixel format on the command line, aarch64 build fix
and amd64 framebuffer rendering.
