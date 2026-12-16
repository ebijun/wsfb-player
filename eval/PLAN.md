# Evaluation & Development Plan for wsfb-player

This document provides context, performance evaluation goals, and roadmap for developers and AI assistants.

## 1. Project Background & Goals
`wsfb-player` is a lightweight video player designed for NetBSD's native `wsdisplay` framebuffer (`/dev/ttyE0`, `/dev/fb0`).
It runs without X11 or Wayland (on a Raspberry Pi it can optionally use the GPU through OpenMAX IL, see below).

## 2. Benchmark & Evaluation History
- **armv6 (Raspberry Pi 1 / Zero)**:
  - Software decoding for 720p H.264 achieves ~17.5 FPS (CPU-bound).
  - Full-screen YUV420P -> RGB32 conversion (`swscale`) lowers throughput to ~7.0-11.5 FPS.
  - Adaptive frame skipping handles delayed frames gracefully.
- **armv7 (Raspberry Pi 2 / 3)**:
  - Multi-threaded decoding (`thread_count = 4`) and NEON flags improve throughput (~9.4 FPS for 720p, higher for 480p).
  - Raspberry Pi 3, 1280x720 shown on 1920x1080: libswscale 94 ms per frame (about 10 FPS), own scaler with 2 threads 19.7 ms (30 FPS, no frame dropped); see `eval/TEST-render-speed.md` and `docs/speedup.svg`.

## 3. Evaluation Tools in `eval/`
- `eval_cpu_decode.c`: Benchmark pure FFmpeg decoding throughput.
- `eval_wsfb_sync.c`: Test native `wsdisplay` rendering with PTS / interval adaptive timer sync.

## 4. Roadmap & Future Scope

### Short-Term Goals (Application Layer)
- [x] **Multi-Architecture & Display Compatibility** (done: `WSDISPLAYIO_LINEBYTES` and the pixel format option were in v1.1.0, NEON detection in `fix/neon-detection`):
  - Exclude `-mfpu=neon` on `aarch64` targets in `Makefile` (NEON is standard in ARMv8).
  - Support `WSDISPLAYIO_LINEBYTES` ioctl in `wsfb_player.c` for accurate stride calculation on x86/amd64 graphics chips.
  - Allow CLI selection of destination pixel formats (`rgb0`, `bgr0`, `0rgb`) to resolve screen corruption on non-standard framebuffers.
- [ ] **Audio Support**: Implement `/dev/audio` (or `/dev/sound0`) PCM output using `libswresample` with Audio-Master-Clock A/V synchronization.
- [x] **Endianness Verification**: Verify Big-Endian color output (`AV_PIX_FMT_0RGB`) on PowerPC architectures (e.g., Nintendo Wii U). Done: colours are correct with the own scaler on the Wii U, 1:1 and scaled (`eval/TEST-render-speed.md` section 9).
- [x] **Speed up color conversion and framebuffer output**:
  - With frame threading the Raspberry Pi 3 (4 cores) reaches only about 9.7 FPS for 1280x720 although the stream is 30 FPS (`eval/TEST-threading.md`), and 4 or 5 decoder threads give the same result.
  - Measured indirectly (`eval/TEST-frame-drop.md` section 6): on the RPi 3 converting and writing one 1920x1080 frame costs about 88 ms on the main thread, against about 2 ms for the decode wait, so the displayed rate is limited to about 11 FPS.
  - Measured (`eval/TEST-render-speed.md` section 6, RPi 3): the framebuffer is not the bottleneck (a cacheable back buffer plus copy gives no gain; copying 8.3 MB takes 8.7 ms). The cost is `swscale`'s scaling: 1280x720 converts in 18 ms (all 302 frames shown, 30 FPS, option `WSFB_NOSCALE=1`), while the 1.5x upscale to 1920x1080 needs 95 ms.
  - Done (`WSFB_SWS_THREADS`, `sws_scale_frame()` with the framebuffer wrapped as a buffer reference): on the RPi 3 two scaler threads reduce the conversion from 95 ms to 57 ms (100 -> 174 of 302 frames shown); 4 threads give no further gain (`eval/TEST-render-speed.md` section 7). Default is still 1 thread; still not 30 FPS.
  - Done (`WSFB_SCALER=1`, `nn_scale.c`): own nearest-neighbour YUV420P scaler. On the RPi 3: 58 ms with 1 thread, 35.5 ms with 2 threads (266 of 302 frames, about 26 FPS) against 95 ms for swscale. 4 threads give no further gain.
  - Result of the second version of `nn_scale.c` (rows expanded in cached memory and copied out): RPi 3, 1920x1080 output, 37 ms with 1 thread and 19.7 ms with 2 threads; with 2 or 4 threads all 302 frames are shown (30 FPS, no drops). `eval/TEST-render-speed.md` section 8.
  - Defaults changed to the own scaler (`WSFB_SCALER=1`) with 2 threads (`WSFB_SWS_THREADS=2`); picture checked on the RPi 3. Not yet checked on the Wii U (2 threads on a different CPU).
  - Wii U (big-endian): 30 FPS and correct colours with the own scaler on a 1:1 picture (`eval/TEST-render-speed.md` section 9). The scaled path is not checked there yet.
  - Remaining ideas: scale in several threads (split the output into horizontal slices, one `SwsContext` per thread), or a dedicated nearest-neighbour upscaler.
  - Earlier hypothesis (the cause is the serial conversion): the remaining time is spent in `sws_scale()` (YUV420P -> 32bpp conversion, `SWS_POINT`) and the writes into the framebuffer, which run serially on the main thread after each decoded frame. On the Wii U `swscale` also has no accelerated conversion for this format (`No accelerated colorspace conversion found from yuv420p to argb`).
  - Measure first: time spent in `avcodec_receive_frame`, `sws_scale` and the framebuffer writes per frame (for example with `clock_gettime`, or by playing with the `sws_scale` call skipped).
  - Ideas: run `swscale` slices in worker threads, convert on a separate thread and overlap it with decoding, scale in the decoder's native resolution (letterboxing, see above) to reduce pixels, or convert to the framebuffer's native format through `sws` flags that have NEON / AltiVec paths.
- [x] **Keep the screen of a program that is already in DUMBFB mode** (mlterm-wscons lost its background after the player exited, because the player always switched to `EMUL`; fixed in branch `fix/keep-previous-display-mode`: if the mode was already `DUMBFB` the screen is copied at the start, the mode is left alone and the copy is written back on exit; works with mlterm-wscons, see `eval/TEST-keep-display-mode.md`)
- [x] **Hardware H.264 decoding on the Raspberry Pi** (branch `perf/hw-decode`: `WSFB_HWDEC=1` decodes and scales on the VideoCore GPU through OpenMAX IL (`hwdec.c`) and shows the picture on a dispmanx layer, black layer below for the bars; CPU use about 0.3 % on an RPi 3 for 720p30. Crashes and hangs (about 1 run in 10-25) were a bug of `raspberrypi-userland` on NetBSD (a mutex that is never created, rejected by `pthread_mutex_lock()`); the one-line fix is in `contrib/pkgsrc-raspberrypi-userland/`, 100+100+100 clean runs after it; see `eval/TEST-hw-decode.md`).
- [ ] **Dirty Region Optimization**: Optimize UI / OSD rendering to minimize CPU memory-bandwidth overhead.
- [ ] **pkgsrc Integration**: Package `wsfb-player` as `multimedia/wsfb-player`.

### Long-Term Goals (Kernel / Driver Layer)
- [ ] **NetBSD Broadcom VC4 DRMKMS Port**:
  - Port Linux `drivers/gpu/drm/vc4` DRM/KMS driver stack into NetBSD's `sys/external/bsd/drm2`.
  - Implement FDT attachment glue (`vc4_fdt.c`) for Broadcom BCM2835/2836/2837/2711 (`/soc/gpu`, `/soc/v3d`, `/soc/hdmi`).
  - Enable `/dev/dri/card0` support on NetBSD/evbarm to unlock hardware-accelerated DRM rendering (`mpv --vo=drm`).


## 5. Known Issues (Code Review, 2026-12-05)

Findings from a static review of `Makefile` and `wsfb_player.c` (not yet verified on hardware).

- [x] **`-mfpu=neon` may still be applied on aarch64** (`Makefile`) (fixed in branch `fix/neon-detection`; confirmed on RPi aarch64 / earmv7hf / earmv6hf, see `eval/TEST-neon-detection.md`):
  - On NetBSD, `uname -m` returns the *machine* (`evbarm`) even on aarch64 boards; the CPU architecture (`aarch64`, `earmv7hf`, `earmv6hf`) is reported by `uname -p`.
  - Because the condition matches `evbarm`, `-mfpu=neon` is likely still added on aarch64 (and also on ARMv6 / RPi1, which has no NEON).
  - Suggested fix: use `uname -p` and add the flag only for `earmv7hf`.
- [x] **Buffer overrun on non-32bpp framebuffers** (`wsfb_player.c`, `sws_getContext`) (fixed in branch `fix/check-fb-depth`: the player now exits with an error unless depth is 32 bpp and stride >= width * 4; verified on Wii U (32 bpp) for no regression, rejection of other depths not tested on hardware, see `eval/TEST-check-fb-depth.md`):
  - The destination format is always 32bpp (`BGR0` / `RGB0` / `0RGB`), but `stride` and `map_size` are derived from the actual framebuffer depth.
  - On 16bpp (or 8bpp) displays, `sws_scale` writes past the end of the mmap'd region.
  - Suggested fix: reject `fbinfo.depth != 32`, or add `RGB565` output for 16bpp.
- [x] **Frame threading is disabled by `AV_CODEC_FLAG_LOW_DELAY`** (fixed in branch `fix/codec-threading`: the flag is no longer set and `thread_count` is auto; measured on RPi 3: 6.57 -> about 9.7 FPS, +48 %, see `eval/TEST-threading.md`):
  - FFmpeg disables `FF_THREAD_FRAME` when `AV_CODEC_FLAG_LOW_DELAY` is set, leaving only slice threading, which is ineffective for single-slice H.264 streams.
  - This likely explains the modest gain on RPi2 (7.92 -> 9.41 FPS with `thread_count=4`).
  - Suggested fix: drop `AV_CODEC_FLAG_LOW_DELAY` (file playback does not need it) and re-benchmark.
- [x] **No decoder flush at EOF** (fixed in branch `fix/decoder-flush`; verified on RPi 3: the frame count is now 302 for 1, 2 and 4 threads, before 300 / 299 / 297, see `eval/TEST-decoder-flush.md`):
  - After `av_read_frame()` returns EOF, `avcodec_send_packet(codec_ctx, NULL)` is never sent, so frames buffered in the decoder (more with frame threading) are lost.
  - Also, a packet rejected with `AVERROR(EAGAIN)` is discarded instead of being resent.
- [x] **Aspect ratio is not preserved** (fixed in branch `fix/keep-aspect`: scaled to fit, centered, black bars, sample aspect ratio considered, `WSFB_STRETCH=1` for the old behavior; verified on RPi 3 with 4:3 and 16:9 videos on a 1920x1280 screen, see `eval/TEST-aspect-ratio.md`):
  - Video is stretched to the full framebuffer size. Letterboxing (scale to fit + centering offset into `g_ws.map`) would also reduce `swscale` work.
- [x] **Missing error checks** (fixed in branch `fix/null-checks`: all five calls are checked and cleaned up through one `out:` label; all five failure paths were forced with `eval/failshim.c` on an RPi 3 and exit with an error message without crashing; `ulimit -v` cannot reach them because under address space exhaustion NetBSD's libc (jemalloc) crashes in an FFmpeg frame worker thread, outside `wsfb-player`; see `eval/TEST-null-checks.md`):
  - The return values of `sws_getContext`, `avcodec_alloc_context3`, `av_packet_alloc`, and `av_frame_alloc` are not checked for `NULL`.
- [x] **Frame skipping is capped at 50%** (fixed in branch `fix/frame-drop`: a late frame is dropped at most `WSFB_MAX_DROP` times in a row (default 3) instead of only the even frames; on an RPi 3 a 10 s clip now plays in 10.2 s instead of 13.9 s, see `eval/TEST-frame-drop.md`):
  - Only even-numbered frames can be dropped (`processed_frames % 2 == 0`), so at most half of the frames are skipped; the RESULTS.md runs hit exactly this cap (150 / 300).
  - The `usleep` check runs before the drop decision; consider deciding drop first and skipping `sws_scale` for any late frame (possibly with a lateness threshold rather than parity).

## 6. Known Issues (Wii U / MATE Desktop, reported 2026-12-05)

Observed on NetBSD/evbppc (Nintendo Wii U) with the MATE desktop started from `~/.xinitrc` via `xinit`.
`ps` shows the X session (`sh ~/.xinitrc`, `uim-xim`) running on `ttyE0`, i.e. the **same wscons screen that `wsfb-player` opens** (`/dev/ttyE0` is tried first).
The causes below are hypotheses from reading the code; they are not yet verified on hardware.

- [x] **Video is corrupted while Eye of MATE displays an animated GIF** (mitigated in branch `fix/detect-x-and-device`: the player refuses to run under X unless `-f` is given; the corruption itself cannot be avoided while X runs, verified on Wii U):
  - **Finding (Wii U, 2026-12-06)**: writing to another wscons screen (`WSFB_DEV=/dev/ttyE1`) while X runs on `ttyE0` does not avoid the corruption, and left the desktop black even after a manual `xrefresh` (see `eval/TEST-detect-x.md` section 9). The corruption cannot be avoided while X is running; the player therefore refuses to start under X unless `-f` is given (branch `fix/detect-x-and-device`, verified on Wii U: see `eval/TEST-detect-x.md` section 9).
  - X and `wsfb-player` mmap and write the same framebuffer. Each GIF frame makes Eye of MATE repaint its own window region over the video.
  - `wsfb-player` has no check for whether X owns the screen.
- [x] **Screen stays black after exit when started on top of the MATE desktop** (fixed in `a5ae785`, branch `fix/restore-screen-on-exit`):
  - **Resolution**: saving/restoring the framebuffer did not help because X does not notice the direct writes. The player now detects X through `/tmp/.X<n>-lock`, finds its authority file from the server's `-auth` argument and runs `xrefresh` 300 ms after leaving DUMBFB mode (tunable with `WSFB_REFRESH_DELAY_MS` / `WSFB_REFRESH_COUNT`). Verified on Wii U; see `eval/TEST-restore-screen.md` section 9. Later found on the Wii U: with MATE's compositing manager on, the repaint is only partial now and then (about 3 runs in 5); turning it off (`org.mate.Marco.general compositing-manager false`) repainted completely 5 times in 5 (section 10). Documented as a workaround in `README.md`; not fixed in the player.
  - Original analysis:
  - `cleanup_wsfb()` clears the whole framebuffer (`memset(ws->map, 0, ...)`), which also erases the desktop contents. X does not know the framebuffer was changed behind its back, so it does not repaint.
  - Only regions the mouse pointer passes over are redrawn (X repaints on pointer/expose events), which confirms that X's own state is intact and only the pixels were lost.
  - Switching `WSDISPLAYIO_MODE_EMUL` back does not restore the X contents.
- Verification results (Wii U, X running on `ttyE0`):
  - `WSDISPLAYIO_GMODE` on `/dev/ttyE0` returns `EMUL` (0) even while X is running, so the mode **cannot be used to detect X**. It also means X does not block the player's `WSDISPLAYIO_SMODE(DUMBFB)`, so both can write the framebuffer at the same time.
  - `/tmp/.X0-lock` (root-owned, 11 bytes = PID + newline) exists while X is running, as does `/tmp/.X11-unix`. These can be used for detection.
  - Ctrl+Alt+F2 does not switch screens under MATE. Note that `ttyE1`-`ttyE3` are `off` in `/etc/ttys`, and whether extra screens exist (`wsconscfg -g`) is not yet checked, so this is not necessarily MATE's fault.
- Proposed fixes:
  - Save the framebuffer contents at start (`stride * height` bytes, ~3.6 MB for 1280x720x32bpp) and restore them on exit instead of clearing to black, in both the normal and signal-driven exit paths.
  - Detect a running X server by reading `/tmp/.X*-lock`, parsing the PID and checking it with `kill(pid, 0)` (`EPERM` also means alive; this avoids false positives from stale lock files). If X is running, print a warning and exit, with an option (for example `-f`) to override.
  - Allow selecting the device with an environment variable or option (for example `WSFB_DEV=/dev/ttyE1`); the device is currently hard-coded to `/dev/ttyE0` first.
  - Document in README that playback should be started from a text console that X is not using, not from an X terminal.
- Information still needed from the device:
  - Output of `wsconscfg -g` (are screens other than `ttyE0` configured?). To create one: `wsconscfg -t 80x25 1`, then set `ttyE1` to `on` in `/etc/ttys`.
  - Whether the corruption persists when the player writes to another virtual terminal (needs the device override above) while X is on `ttyE0`. Testing with a lighter window manager such as `twm` instead of MATE may help isolate key-binding issues.
