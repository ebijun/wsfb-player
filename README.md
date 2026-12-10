# wsfb-player

A lightweight, zero-dependency video player for NetBSD's `wsdisplay` / `wsfb` framebuffer.

`wsfb-player` uses **FFmpeg** for decoding and renders frames directly into NetBSD's native `/dev/ttyE0` or `/dev/fb0` framebuffer memory map (`WSDISPLAYIO_MODE_DUMBFB`), bypassing X11, Wayland, and legacy OpenMAX APIs.

## Features

- **Direct Framebuffer Rendering**: Renders directly to NetBSD `wsdisplay` (`/dev/ttyE0` / `/dev/fb0`).
- **FFmpeg 7 Support**: Fast H.264 video decoding with multi-threading support.
- **Adaptive Frame Synchronization**: Dynamic frame-skipping mechanism to prevent audio/time desynchronization on lower-spec hardware (e.g., Raspberry Pi 1/2/3, Wii U).
- **Safe Signal Handling**: Automatically restores the console text mode (`WSDISPLAYIO_MODE_EMUL`) upon `Ctrl+C` or `SIGTERM`.

## Prerequisites

On NetBSD, install FFmpeg 7 via `pkgin`:

```bash
pkgin install ffmpeg7

````

## Building

``` bash
make

```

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
  desktop is repainted (`WSFB_REFRESH_DELAY_MS`, `WSFB_REFRESH_COUNT` tune this)
  This does not repaint everything when the window manager uses **compositing**
  (for example MATE's marco): only part of the desktop comes back. Turn the compositor
  off, e.g. `gsettings set org.mate.Marco.general compositing-manager false`, or run
  `xrefresh` yourself after the player exits..
- If another program already draws on the screen in DUMBFB mode (for example `mlterm-wscons`
  on wscons), the player keeps a copy of the screen and puts it back on exit instead of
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

### Pixel Format Option (for amd64 / x86 framebuffers)

If screen distortion or incorrect colors occur (e.g., on `amd64` GPUs), specify the pixel format explicitly:

``` bash
./wsfb-player /path/to/video.mp4 rgb0
# Supported options: bgr0 (default), rgb0, 0rgb

```

## License

2-Clause BSD License


