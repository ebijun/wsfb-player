# Changes

## 1.2.0 (not tagged yet)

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
