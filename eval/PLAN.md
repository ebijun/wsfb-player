# Evaluation & Development Plan for wsfb-player

This document provides context, performance evaluation goals, and roadmap for developers and AI assistants.

## 1. Project Background & Goals
`wsfb-player` is a lightweight video player designed for NetBSD's native `wsdisplay` framebuffer (`/dev/ttyE0`, `/dev/fb0`).
It runs without X11, Wayland, or legacy OpenMAX APIs.

## 2. Benchmark & Evaluation History
- **armv6 (Raspberry Pi 1 / Zero)**:
  - Software decoding for 720p H.264 achieves ~17.5 FPS (CPU-bound).
  - Full-screen YUV420P -> RGB32 conversion (`swscale`) lowers throughput to ~7.0-11.5 FPS.
  - Adaptive frame skipping handles delayed frames gracefully.
- **armv7 (Raspberry Pi 2 / 3)**:
  - Multi-threaded decoding (`thread_count = 4`) and NEON flags improve throughput (~9.4 FPS for 720p, higher for 480p).

## 3. Evaluation Tools in `eval/`
- `eval_cpu_decode.c`: Benchmark pure FFmpeg decoding throughput.
- `eval_wsfb_sync.c`: Test native `wsdisplay` rendering with PTS / interval adaptive timer sync.

## 4. Roadmap & Future Scope

### Short-Term Goals (Application Layer)
- [ ] **Multi-Architecture & Display Compatibility**:
  - Exclude `-mfpu=neon` on `aarch64` targets in `Makefile` (NEON is standard in ARMv8).
  - Support `WSDISPLAYIO_LINEBYTES` ioctl in `wsfb_player.c` for accurate stride calculation on x86/amd64 graphics chips.
  - Allow CLI selection of destination pixel formats (`rgb0`, `bgr0`, `0rgb`) to resolve screen corruption on non-standard framebuffers.
- [ ] **Audio Support**: Implement `/dev/audio` (or `/dev/sound0`) PCM output using `libswresample` with Audio-Master-Clock A/V synchronization.
- [ ] **Endianness Verification**: Verify Big-Endian color output (`AV_PIX_FMT_0RGB`) on PowerPC architectures (e.g., Nintendo Wii U).
- [ ] **Dirty Region Optimization**: Optimize UI / OSD rendering to minimize CPU memory-bandwidth overhead.
- [ ] **pkgsrc Integration**: Package `wsfb-player` as `multimedia/wsfb-player`.

### Long-Term Goals (Kernel / Driver Layer)
- [ ] **NetBSD Broadcom VC4 DRMKMS Port**:
  - Port Linux `drivers/gpu/drm/vc4` DRM/KMS driver stack into NetBSD's `sys/external/bsd/drm2`.
  - Implement FDT attachment glue (`vc4_fdt.c`) for Broadcom BCM2835/2836/2837/2711 (`/soc/gpu`, `/soc/v3d`, `/soc/hdmi`).
  - Enable `/dev/dri/card0` support on NetBSD/evbarm to unlock hardware-accelerated DRM rendering (`mpv --vo=drm`).


## 5. Known Issues (Code Review, 2026-12-05)

Findings from a static review of `Makefile` and `wsfb_player.c` (not yet verified on hardware).

- [ ] **`-mfpu=neon` may still be applied on aarch64** (`Makefile`):
  - On NetBSD, `uname -m` returns the *machine* (`evbarm`) even on aarch64 boards; the CPU architecture (`aarch64`, `earmv7hf`, `earmv6hf`) is reported by `uname -p`.
  - Because the condition matches `evbarm`, `-mfpu=neon` is likely still added on aarch64 (and also on ARMv6 / RPi1, which has no NEON).
  - Suggested fix: use `uname -p` and add the flag only for `earmv7hf`.
- [ ] **Buffer overrun on non-32bpp framebuffers** (`wsfb_player.c`, `sws_getContext`):
  - The destination format is always 32bpp (`BGR0` / `RGB0` / `0RGB`), but `stride` and `map_size` are derived from the actual framebuffer depth.
  - On 16bpp (or 8bpp) displays, `sws_scale` writes past the end of the mmap'd region.
  - Suggested fix: reject `fbinfo.depth != 32`, or add `RGB565` output for 16bpp.
- [ ] **Frame threading is disabled by `AV_CODEC_FLAG_LOW_DELAY`**:
  - FFmpeg disables `FF_THREAD_FRAME` when `AV_CODEC_FLAG_LOW_DELAY` is set, leaving only slice threading, which is ineffective for single-slice H.264 streams.
  - This likely explains the modest gain on RPi2 (7.92 -> 9.41 FPS with `thread_count=4`).
  - Suggested fix: drop `AV_CODEC_FLAG_LOW_DELAY` (file playback does not need it) and re-benchmark.
- [ ] **No decoder flush at EOF**:
  - After `av_read_frame()` returns EOF, `avcodec_send_packet(codec_ctx, NULL)` is never sent, so frames buffered in the decoder (more with frame threading) are lost.
  - Also, a packet rejected with `AVERROR(EAGAIN)` is discarded instead of being resent.
- [ ] **Aspect ratio is not preserved**:
  - Video is stretched to the full framebuffer size. Letterboxing (scale to fit + centering offset into `g_ws.map`) would also reduce `swscale` work.
- [ ] **Missing error checks**:
  - The return values of `sws_getContext`, `avcodec_alloc_context3`, `av_packet_alloc`, and `av_frame_alloc` are not checked for `NULL`.
- [ ] **Frame skipping is capped at 50%**:
  - Only even-numbered frames can be dropped (`processed_frames % 2 == 0`), so at most half of the frames are skipped; the RESULTS.md runs hit exactly this cap (150 / 300).
  - The `usleep` check runs before the drop decision; consider deciding drop first and skipping `sws_scale` for any late frame (possibly with a lateness threshold rather than parity).
