# Test Procedure: Colour Conversion and Framebuffer Output Speed

Branch: `perf/render-speed`

On the Raspberry Pi 3 the main thread spends about 88 ms to convert and write one
1920x1080 frame (`TEST-frame-drop.md` section 6), which limits the display to
about 11 FPS. `sws_scale()` currently writes straight into the memory-mapped
framebuffer, which is normally uncached / write-combined: the colour conversion
(many small, scattered writes) may be slow there. This branch adds ways to
measure and to try alternatives, **all off by default** so nothing changes until
the numbers say which one helps:

| Environment variable | Effect |
|---|---|
| `WSFB_STATS=1` | At the end print the average `Convert` (`sws_scale`) and `Copy` time per rendered frame |
| `WSFB_BACKBUF=1` | *(removed again: no gain, see section 6)* Convert into a malloc'ed back buffer, then copy to the framebuffer |
| `WSFB_NOSCALE=1` | Show the video 1:1, centered, without scaling when it fits the screen (1280x720 instead of 1920x1080 here: 2.25 times fewer pixels). The sample aspect ratio is ignored in this mode |

A line `Render: ...` shows the mode in use.

## 1. Build

```sh
cd /path/to/wsfb-player
git fetch origin && git checkout perf/render-speed && git pull origin perf/render-speed
make clean && make
V=/home/jun/short10.mp4        # 1280x720, 10 s
sudo -v
```

## 2. Measure the four combinations

Text console (or add `-f` under X). Default frame dropping stays on, so each run
takes about 10 s; the times are averages per **rendered** frame.

```sh
run() {
  echo "== $*"
  sudo env WSFB_STATS=1 "$@" ./wsfb-player "$V" | egrep 'Render|Display|Rendered|Dropped|Total Elapsed|Convert|Copy'
}
run WSFB_BACKBUF=0 WSFB_NOSCALE=0
run WSFB_BACKBUF=1 WSFB_NOSCALE=0
run WSFB_BACKBUF=0 WSFB_NOSCALE=1
run WSFB_BACKBUF=1 WSFB_NOSCALE=1
```

## 3. What to look at

- `Convert` of the first run is the cost of today's path. If it is close to the
  88 ms estimated above, the conversion into the framebuffer is the bottleneck.
- Second run: `Convert` drops a lot and `Copy` is small -> the framebuffer
  memory is the slow part and the back buffer helps. If `Convert + Copy` is not
  smaller than the first run's `Convert`, the framebuffer is not the problem and
  the conversion (`swscale` on the CPU) is.
- Third run: fewer pixels; shows how much of the cost scales with the output size.
- `Rendered` and `Total Elapsed` show the effect on playback (with more
  frames rendered, the picture is smoother).
- Check the picture of every mode: no tearing garbage, bars black (the 1:1 mode
  has large bars), the colours are correct.

## 4. Check on other boards (optional)

Repeat run 1 and 2 on the aarch64 and the earmv6hf Raspberry Pi, and on the Wii U
(where `swscale` has no accelerated conversion for this format).

## 5. Result template

```
Date / device / OS version / screen:
run 1 (default):          Convert=  Copy=  Rendered=  Elapsed=
run 2 (BACKBUF):          Convert=  Copy=  Rendered=  Elapsed=
run 3 (NOSCALE):          Convert=  Copy=  Rendered=  Elapsed=
run 4 (BACKBUF+NOSCALE):  Convert=  Copy=  Rendered=  Elapsed=
Picture OK in all modes:
```

## 6. Results (Raspberry Pi 3 Model B, earmv7hf, 1920x1280 screen, `short10.mp4` 1280x720, 2026-12-06)

Build `bfb35da`, default frame dropping, threads auto. The picture was correct
in all four modes.

| Mode | Output | Convert | Copy | Rendered | Dropped | Elapsed |
|---|---|---|---|---|---|---|
| default (straight into the framebuffer) | 1920x1080 | 94.78 ms | 0.01 ms | 99 | 203 | 10.14 s |
| `WSFB_BACKBUF=1` | 1920x1080 | 85.48 ms | 8.68 ms | 101 | 201 | 10.15 s |
| `WSFB_NOSCALE=1` | 1280x720 | 18.38 ms | 0.00 ms | 302 | 0 | 10.09 s |
| `WSFB_BACKBUF=1 WSFB_NOSCALE=1` | 1280x720 | 16.26 ms | 4.21 ms | 301 | 1 | 10.09 s |

Conclusions:

- **The framebuffer memory is not the bottleneck.** The back buffer does not
  help: `Convert + Copy` is 94.2 ms against 94.8 ms (scaled) and 20.5 ms against
  18.4 ms (1:1). Copying 8.3 MB takes 8.7 ms (about 950 MB/s), which is fast.
- **The cost is `swscale`'s scaling.** 1280x720 (0.92 Mpixel) converts in 18 ms
  while 1920x1080 (2.07 Mpixel, 2.25 times as many pixels) needs 95 ms, more than
  5 times as long.
- `WSFB_NOSCALE=1` plays all 302 frames without dropping any (full 30 FPS), at
  the price of a smaller, centered picture.
- The warning `No accelerated colorspace conversion found from yuv420p to bgra`
  appears only without scaling: `swscale` has no accelerated conversion for
  this format pair on this build; the 1:1 path is still fast enough (18 ms).
- `WSFB_BACKBUF` is therefore removed again (no benefit).

## 7. Scaler threads (`WSFB_SWS_THREADS`)

Section 6 shows the cost is the CPU scaling in `swscale`. libswscale can split a
frame into horizontal slices and run them in several threads (the `threads`
option of its context, FFmpeg 5 and later). `WSFB_SWS_THREADS=<n>` uses it
(default `1` = unchanged behaviour, `0` = one thread per CPU). The context is then
created with `sws_alloc_context()` + options + `sws_init_context()` instead of
`sws_getContext()`; if that fails the player prints
`Warning: threaded scaler (<n> threads) is not available, using one thread` and
continues with one thread. The `Render:` line shows the thread count.

### Measure (scaled, 1920x1080 output, the slow case)

```sh
cd /path/to/wsfb-player
git fetch origin && git checkout perf/render-speed && git pull origin perf/render-speed
make clean && make
V=/home/jun/short10.mp4
sudo -v
run() {
  echo "== $*"
  sudo env WSFB_STATS=1 "$@" ./wsfb-player "$V" | egrep 'Render|Display|Rendered|Dropped|Total Elapsed|Convert|Warning'
}
run WSFB_SWS_THREADS=1
run WSFB_SWS_THREADS=2
run WSFB_SWS_THREADS=3
run WSFB_SWS_THREADS=4
run WSFB_SWS_THREADS=0
```

Look at:

- `Convert` per rendered frame (95 ms with one thread): does it fall with more
  threads, and where does it stop falling? The decoder threads (5) share the 4
  cores, so 2 or 3 scaler threads may be better than 4.
- `Rendered` / `Dropped` / `Total Elapsed`: more frames rendered is the goal; all
  302 would be a full 30 FPS.
- The warning line: if present, `swscale` rejected the threaded setup.
- The picture: correct colours, no stripes or seams where the slices meet.

### Result template

```
Date / device / OS version:
SWS_THREADS=1: Convert=  Rendered=  Dropped=  Elapsed=
SWS_THREADS=2:
SWS_THREADS=3:
SWS_THREADS=4:
SWS_THREADS=0:
Warning printed:       yes / no
Picture OK (no seams): yes / no
```

### Result of the first try (build `854f1b0`, `sws_scale()`), RPi 3, 2026-12-06

| `WSFB_SWS_THREADS` | Convert | Rendered | Dropped | Elapsed |
|---|---|---|---|---|
| 1 | 95.55 ms | 101 | 201 | 10.22 s |
| 2 | 96.51 ms | 99 | 203 | 10.18 s |
| 3 | 93.10 ms | 102 | 200 | 10.19 s |
| 4 | 92.18 ms | 108 | 194 | 10.17 s |
| 0 (auto) | 92.35 ms | 104 | 198 | 10.19 s |

No warning and a correct picture, but **no speed-up**: the threaded context was
created, yet `sws_scale()` did not use the threads (presumably libswscale's slice
threading only works through `sws_scale_frame()`).

### Second try: `sws_scale_frame()`

When `WSFB_SWS_THREADS` is not 1 the player now calls
`sws_scale_frame(ctx, dst_frame, frame)`, where `dst_frame` is an `AVFrame` that
describes the picture area of the framebuffer (`data[0]`, `linesize[0]`,
format, size; it owns no memory). With 1 thread `sws_scale()` is used as before.
Run the same five commands again; the picture must stay correct and `Convert`
should fall if the threads are used. If `Convert` still stays at about 95 ms the
option does not help and the next step would be a scaler of our own (one
`SwsContext` per horizontal band of the picture, run in worker threads), or the
1:1 mode (`WSFB_NOSCALE=1`, 18 ms, all frames shown).

### Result of the second try (build `4b9bb3a`): invalid, nothing was drawn

| `WSFB_SWS_THREADS` | Convert | Rendered | Dropped | Elapsed |
|---|---|---|---|---|
| 1 | 94.83 ms | 100 | 202 | 10.18 s |
| 2 | 42.49 ms | 234 | 68 | 10.17 s |
| 4 | 40.19 ms | 234 | 68 | 10.10 s |

With 2 and 4 threads the numbers looked much better **but the screen stayed
black**: nothing was written to the framebuffer, so these times are not valid.
`sws_scale_frame()` allocates its own buffer when the destination frame has no
buffer reference (`buf[0]`), and ignores `data[0]`; the converted picture went to
that internal buffer. The return value was not checked either, so a failure would
have gone unnoticed. Always check the picture, not only the numbers.

### Third try: wrap the framebuffer in a buffer reference

The picture area of the framebuffer is now wrapped with `av_buffer_create()`
(with a free function that does nothing) and set as `dst_frame->buf[0]`, so that
`sws_scale_frame()` writes into it. The return value is checked: on failure
`Warning: sws_scale_frame() failed (<code>), using sws_scale()` is printed once and
`sws_scale()` is used from then on. Run the commands of the first try again
(`WSFB_SWS_THREADS=1, 2, 4`) and check:

- **the picture is on the screen** (not black), colours correct, no seams;
- `Convert` against the 95 ms of one thread;
- no `Warning: sws_scale_frame() failed` line.

### Result of the third try (build `c96ab5e`), RPi 3, 2026-12-06

The picture is shown correctly for every setting (no black screen, colours
correct, no seams) and there is no `sws_scale_frame()` warning.

| `WSFB_SWS_THREADS` | Convert (ms/frame) | Rendered | Dropped |
|-------------------:|-------------------:|---------:|--------:|
| 1                  | 94.35              | 100      | 202     |
| 2                  | 56.81              | 174      | 128     |
| 4                  | 58.26              | 164      | 138     |

- Threaded scaling works: 2 threads cut the conversion time by about 40 %
  (95 -> 57 ms) and raise the shown frames from 100 to 174 of 302 (about 17 FPS).
- 4 threads are no better than 2 (58 ms), so the gain stops at 2 threads.
  Probably the scaling is limited by memory bandwidth, or by the decoder
  threads using the same cores.
- Still short of 30 FPS (the 1:1 case is 18 ms). Further ideas: a cheaper
  scaler for the upscale, or `WSFB_NOSCALE` as a documented option.

## 8. Own nearest-neighbour scaler (`WSFB_SCALER=nn`)

`nn_scale.c` converts YUV420P (BT.601, limited range) to the framebuffer format
and scales by nearest neighbour. Every source row is converted once into a line
buffer and expanded to the destination rows that use it; the framebuffer is only
written. `WSFB_SWS_THREADS` also sets its number of threads (horizontal bands,
0 = one per CPU). Other pixel formats and full-range video go through libswscale.
On a Linux host the result differs from `swscale` by at most 3 per colour channel,
and 1 and 4 threads give identical output.

On the RPi 3 (text console, or `-f` under X), build and run:

```sh
git fetch origin && git checkout perf/render-speed && git pull origin perf/render-speed
git log --oneline -1
make clean && make
V=/home/jun/short10.mp4
sudo -v
run() {
  echo "== $*"
  sudo env WSFB_STATS=1 "$@" ./wsfb-player "$V" | egrep 'Render|Display|Rendered|Dropped|Total Elapsed|Convert|Warning'
}
run WSFB_SCALER=1 WSFB_SWS_THREADS=1
run WSFB_SCALER=1 WSFB_SWS_THREADS=2
run WSFB_SCALER=1 WSFB_SWS_THREADS=4
```

Check for each run: `Render: own scaler (nn)` is printed; the picture is correct
(colours, no seams between bands, no tearing artefacts; nearest neighbour looks a
little blocky compared with the previous result, which is expected); `Convert`
compared with 95 ms (swscale, 1 thread) and 57 ms (swscale, 2 threads); `Rendered`
should approach 302.

### Result (build `ed926c5`), RPi 3, 2026-12-06

| scaler / threads | Convert (ms/frame) | Rendered | Dropped |
|------------------|-------------------:|---------:|--------:|
| swscale / 1      | 94.35              | 100      | 202     |
| swscale / 2      | 56.81              | 174      | 128     |
| own nn / 1       | 58.38              | 170      | 132     |
| own nn / 2       | 35.54              | 266      | 36      |
| own nn / 4       | 37.76              | 247      | 55      |

- One thread of the own scaler is as fast as two swscale threads; two threads
  give 35.5 ms and 266 of 302 frames (about 26 FPS).
- 4 threads are again no better than 2.
- Picture quality: correct. A red wavy line seen on the right side was a loose HDMI connection of the display, not a software problem.

### Second version of the own scaler (expand in cached memory, then copy)

Changes: an expanded destination row is built in cached memory and copied to the
framebuffer with `memcpy()` (rows that share a source row are copied again from
that buffer; the framebuffer is never read), and the conversion loop no longer
reloads its tables after every store. Same output as before. Run the same
commands as above (`WSFB_SCALER=1`, `WSFB_SWS_THREADS=1, 2, 4`) after
`git pull` and `make`, and compare `Convert` with 58 / 35.5 / 37.8 ms.

### Result of the second version (build `85d1a3f`), RPi 3, 2026-12-06

| own nn / threads | Convert (ms/frame) | Rendered | Dropped |
|-----------------:|-------------------:|---------:|--------:|
| 1                | 36.82              | 270      | 32      |
| 2                | 19.72              | 302      | 0       |
| 4                | 18.10              | 302      | 0       |

- One thread went from 58 to 37 ms, two threads from 35.5 to 19.7 ms.
- With 2 or 4 threads all 302 frames are shown (30 FPS, nothing dropped) for the
  scaled 1920x1080 picture, the same as the 1:1 case.

### Result of the default settings (build `f3d931c`), RPi 3, 2026-12-06

Run without any environment variable besides `WSFB_STATS=1`:

```
Render: own scaler (nn) threads 2
Rendered Frames : 302 frames
Dropped Frames  : 0 frames
Convert         : 19.67 ms/frame
```

The own scaler with 2 threads is used by default and shows all 302 frames
(1920x1080 output). The picture is correct. Not yet checked on the Wii U.

## 9. Wii U (big-endian, 1280x720 screen, `short10.mp4` 1280x720), 2026-12-06

Build `22ca042`. The screen is as large as the video, so the picture is shown 1:1
(`Display: 1280x720 at (0,0)`): the colour conversion ran, the horizontal expansion
and the band split with scaling did not.

| scaler / threads | Convert (ms/frame) | Rendered | Dropped |
|------------------|-------------------:|---------:|--------:|
| own nn / 2       | 11.37              | 300      | 2       |
| swscale / 1      | 14.29              | 300      | 2       |
| own nn / 1       | 16.19              | 300      | 2       |

- 30 FPS is kept with every setting (the 2 dropped frames are the same everywhere).
- **Colours are correct** with the own scaler on the big-endian machine.
- `No accelerated colorspace conversion found from yuv420p to argb` is printed even
  with the own scaler, because the unused swscale contexts are still created. Harmless.
- Scaled path (`small.mp4`, 640x360 shown at 1280x720, `Display: 1280x720 at (0,0)`):

  | scaler / threads | Convert (ms/frame) | Rendered | Dropped |
  |------------------|-------------------:|---------:|--------:|
  | own nn / 2       | 9.62               | 150      | 0       |
  | swscale / 1      | 20.84              | 150      | 0       |

  The own scaler is about twice as fast as swscale, shows all 150 frames, and the
  picture is correct: colours right, no seams between the bands.
- Aspect ratio (`s43.mp4`, 640x480): `Display: 960x720 at (160,0)` on the 1280x720
  screen, 150 frames shown, 0 dropped. The picture is not stretched, centred, and the
  side bars are pure black. `WSFB_STRETCH=1` gives `Display: 1280x720 at (0,0)`.
- Ctrl-C during playback: the player exits, the text console comes back, keyboard input
  works and the player can be started again. No problem.
- Not checked yet on the Wii U: X running.
