# wsfb-player

A lightweight, zero-dependency video player for NetBSD's `wsdisplay` / `wsfb` framebuffer.

`wsfb-player` uses **FFmpeg** for decoding and renders frames directly into NetBSD's native `/dev/ttyE0` or `/dev/fb0` framebuffer memory map (`WSDISPLAYIO_MODE_DUMBFB`), bypassing X11 and Wayland.  On a Raspberry Pi it can optionally decode H.264 on the GPU (see *Hardware decoding on the Raspberry Pi*).

## Features

- **Direct Framebuffer Rendering**: Renders directly to NetBSD `wsdisplay` (`/dev/ttyE0` / `/dev/fb0`).
- **FFmpeg 7 Support**: H.264 decoding with frame threading.
- **Fast scaling**: an own multi-threaded nearest-neighbour scaler (YUV420P to 32 bpp) shows a 1280x720 video on a 1920x1080 area at 30 FPS on a Raspberry Pi 3.
- **Hardware H.264 decoding (optional, Raspberry Pi)**: `WSFB_HWDEC=1` decodes and scales on the VideoCore GPU through OpenMAX IL; the CPU load is almost zero.
- **Aspect ratio kept**: scaled to fit and centered, with black bars.
- **Adaptive Frame Synchronization**: a late frame is dropped (at most 3 in a row) so that playback keeps up with the clock on lower-spec hardware (Raspberry Pi 1/2/3, Wii U).
- **Safe exit**: restores the console on `Ctrl+C` or `SIGTERM`, repaints a running X desktop and keeps the screen of a program that was already drawing (for example `mlterm-wscons`).
- Tested on NetBSD/evbarm (Raspberry Pi 3 earmv7hf, aarch64, earmv6hf) and the Nintendo Wii U (big-endian PowerPC).

## Prerequisites

On NetBSD, install FFmpeg 7 via `pkgin`:

```bash
pkgin install ffmpeg7

````

## Building

``` bash
make

```

This is NetBSD's `make` (BSD make). `-mfpu=neon` is added only on `earmv7hf`
(override the detection with `make WSFB_ARCH=<arch>`).

## Usage

Run with root privileges (required for framebuffer device access):

```bash
./wsfb-player /path/to/video.mp4 [pixel_format]

```

### Options and environment

```bash
./wsfb-player [-f] /path/to/video.mp4 [pixel_format]
WSFB_DEV=/dev/ttyE1 ./wsfb-player /path/to/video.mp4
```

- If an X server is running (detected via `/tmp/.X<n>-lock`), `wsfb-player`
  refuses to start because X and the player would write the same framebuffer
  and the video gets corrupted whenever an X client repaints. Run it from a
  text console, or use `-f` to play anyway.
- When it exits while X is running, the player runs `xrefresh` so that the
  desktop is repainted (`WSFB_REFRESH_DELAY_MS`, `WSFB_REFRESH_COUNT` tune this).
  This does not repaint everything when the window manager uses **compositing**
  (for example MATE's marco): only part of the desktop comes back. Turn the compositor
  off, e.g. `gsettings set org.mate.Marco.general compositing-manager false`, or run
  `xrefresh` yourself after the player exits.
- If another program already draws on the screen in DUMBFB mode (for example `mlterm-wscons`),
  the player keeps a copy of the screen and puts it back on exit instead of
  switching to the text console. While the video plays that program must not draw, or the
  video breaks: `contrib/play-suspend.sh VIDEO [PROCESS]` stops it (`SIGSTOP`, default
  `mlterm-wscons`) during playback and continues it afterwards (useful from cron or ssh; a
  stopped terminal does not read the keyboard, so Ctrl-C does not work in it).
- The video keeps its aspect ratio (the sample aspect ratio of the stream is taken
  into account): it is scaled to fit the screen and centered, with black bars.
  `WSFB_STRETCH=1` stretches it to the whole screen instead.
- Scaling and colour conversion use an own nearest-neighbour scaler (YUV420P,
  split into bands over 2 threads), which on a Raspberry Pi 3 shows a 1280x720
  video on a 1920x1080 area at the full 30 FPS. `WSFB_SWS_THREADS=<n>` sets the
  number of threads (`0` = one per CPU; use `1` on a single-core machine) and
  `WSFB_SCALER=0` uses libswscale instead (smoother picture, but about 5 times
  slower). Other pixel formats and full-range video always use libswscale.
  `WSFB_NOSCALE=1` shows the video 1:1 without scaling.
- `WSFB_DEV` selects the display device (default: `/dev/ttyE0`, then `/dev/fb0`).
  It is **not** a workaround for X: on the Wii U, writing to another wscons screen
  (e.g. `/dev/ttyE1`) while X runs on `ttyE0` still corrupts the video and may leave
  the desktop black after exit even after `xrefresh`. Stop X instead.

### Environment variables

| Variable | Default | Meaning |
|---|---|---|
| `WSFB_DEV` | `/dev/ttyE0`, then `/dev/fb0` | display device |
| `WSFB_STRETCH` | 0 | 1: stretch the video to the whole screen (no aspect ratio) |
| `WSFB_NOSCALE` | 0 | 1: show the video 1:1, centered, without scaling |
| `WSFB_SCALER` | 1 | 0: use libswscale instead of the own scaler |
| `WSFB_SWS_THREADS` | 2 | threads for scaling (0 = one per CPU) |
| `WSFB_THREADS` | 0 | decoder threads (0 = auto) |
| `WSFB_LOW_DELAY` | 0 | 1: set `AV_CODEC_FLAG_LOW_DELAY` (turns frame threading off) |
| `WSFB_LATE_MS` | 66 | a frame later than this is dropped |
| `WSFB_MAX_DROP` | 3 | most frames dropped in a row (0 = never drop) |
| `WSFB_HWDEC` | 0 | 1: decode H.264 on the Raspberry Pi GPU (needs `raspberrypi-userland`, see below) |
| `WSFB_STATS` | 0 | 1: print the time spent in scaling at the end |
| `WSFB_REFRESH_DELAY_MS` | 300 | wait before `xrefresh` after leaving DUMBFB |
| `WSFB_REFRESH_COUNT` | 1 | number of `xrefresh` runs |

### Hardware decoding on the Raspberry Pi

With `misc/raspberrypi-userland` installed, `make` also builds an OpenMAX IL
path (it is skipped when the package or its `ilclient` sources under
`/usr/pkg/src/hello_pi/libs/ilclient` are missing; `make WITH_HWDEC=no` turns it off):

```
WSFB_HWDEC=1 ./wsfb-player video.mp4      # as root: /dev/vchiq is root only
```

With `sudo`, pass the variable through `env`: `sudo env WSFB_HWDEC=1 ./wsfb-player video.mp4`.
`WSFB_HWDEC=1 sudo ...` does not work, because `sudo` removes the variable, and the
software path is used without a message.

- H.264, 8-bit 4:2:0, up to 1920x1088.  Other streams fall back to the software path.
- The picture is shown on a dispmanx layer above the console: the wscons frame
  buffer is not used, so an X server or `mlterm-wscons` may keep running.
  The aspect ratio is kept (`WSFB_STRETCH=1` fills the screen).
- On a Raspberry Pi 3 a 720p video plays at its frame rate with about 0.3 % CPU.

**Patch needed.**  `raspberrypi-userland-20170109` has a bug that makes
OpenMAX programs crash or hang in about one run out of 10-25 on NetBSD: the
mutex that protects the free message buffers of `libvchiq_arm` is never
created, and NetBSD's `pthread_mutex_lock()` rejects a zero-filled mutex
(Linux accepts it).  Apply
`contrib/pkgsrc-raspberrypi-userland/patch-interface_vchiq__arm_vchiq__lib.c`
(see the README there; reported as NetBSD PR pkg/61202).  With the patch, 300 runs in a row (100 with an early exit, 100 with the orderly teardown, 100 with the final code) were clean.
`contrib/pkgsrc-raspberrypi-userland/` also has a build fix for gcc 14
(`raspividyuv` fails without `<libgen.h>`; seen on earmv6hf).

**Tested with** (hardware decoding):

| | |
|---|---|
| Board | Raspberry Pi 3 Model B Rev 1.2 (earmv7hf) |
| Firmware | `vcgencmd version`: **Dec 5 2024** |
| Packages | `raspberrypi-userland-20170109nb4` (with the patch above), FFmpeg 7 |
| Video | H.264, 640x360 to 1280x720, up to 25 minutes; about 900 files in a row.  A 1920x1080, 60 fps, 12 Mbps video (3 min 18 s) plays to the end 3 times out of 3 with the patch; without it the same video crashed or stalled in 3 runs out of 3 |

A second board, 1280x720 video on a 1280x720 screen:

| | |
|---|---|
| Board | Raspberry Pi 2 Model B Rev 1.2 (BCM2837, Cortex-A53), NetBSD 11.99.5 `RPI2` kernel, **earmv6hf** userland (no NEON) |
| Firmware | **Dec 5 2024** |
| Packages | `raspberrypi-userland-20170109nb3` (built from a tree that already had the patch above, so it is **patched**; `PKGREVISION` was not bumped yet; replaced by nb4 after the test), `ffmpeg7-7.1.5nb5` |
| Software path | 21.7 FPS, 871 of 3164 frames dropped (stopped after 105 s) |
| Hardware path | the whole 242 s video (7276 packets) in real time |

**Does not work: the firmware of Nov 25 2026.**  With that firmware on the same
board, `vc_dispmanx_display_open()` of `raspberrypi-userland-20170109` fails for
every display number (0 to 7), so no picture is shown; the sample `hello_video`
of the package shows nothing either.  The decoder still consumes the stream, so
`wsfb-player` finishes normally and prints `could not create the black
background`.  Without a newer userland, use the software path (leave
`WSFB_HWDEC` unset) or an older firmware.  See `eval/TEST-hw-decode.md`.

**Known issue: a rare stall.**  In a loop over many different files, the GPU
stopped returning buffers 3 times in about 900 plays (power and temperature
were fine, the cause is not known).  `wsfb-player` notices after 5 s, gives the
teardown 20 s and then exits with status 3 (a watchdog covers the whole run: 30 s for the
setup, 20 s without progress while playing, 20 s for the teardown, with the messages
`setup timeout`, `playback timeout`, `teardown timeout`), so a script that plays a list of
files goes on with the next one; the next file plays normally.  A script can
play the same file again when the status is 3.  Details in
`eval/TEST-hw-decode.md`, section 9.

### Pixel Format Option (for amd64 / x86 framebuffers)

If screen distortion or incorrect colors occur (e.g., on `amd64` GPUs), specify the pixel format explicitly:

``` bash
./wsfb-player /path/to/video.mp4 rgb0
# Supported options: bgr0 (default on little-endian), 0rgb (default on big-endian), rgb0

```

## Documentation

- `CHANGES.md`: changes per version.
- `eval/PLAN.md`: background, evaluation history, roadmap and the list of fixed issues.
- `eval/TEST-*.md`: test procedures and the results measured on the hardware, one file per problem.
- `contrib/play-suspend.sh`: play while another program that draws on the screen is stopped.
- `docs/`: slides of the talk at Open Source Conference (`osc-slides.md` for Marp,
  `osc-slides.rst` for reST; `make slides` writes `docs/osc-slides.html` and `make slides-pptx` writes
  `docs/osc-slides.pptx` with Marp CLI).

## License

2-Clause BSD License


