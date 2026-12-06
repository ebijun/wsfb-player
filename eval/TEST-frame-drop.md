# Test Procedure: Frame Dropping

Branch: `fix/frame-drop`

The old rule dropped a late frame only if its number was even
(`processed_frames % 2 == 0`), so at most every second frame (50 %) could be
dropped. On a slow board that was not enough to keep up with the clock: on the
Raspberry Pi 3 a 10 s clip (302 frames at 30 FPS) took 13.5 s and rendered
exactly 151 frames, dropping the other 151 (the cap).

The new rule (`should_drop()`): a frame that is later than `WSFB_LATE_MS`
(default 66 ms, as before) is dropped, but at most `WSFB_MAX_DROP` frames in a
row (default 3, `0` disables dropping). Decoding still happens for every frame;
dropping skips the colour conversion and the framebuffer write, so playback
catches up with the clock. The picture keeps being updated at least every
`WSFB_MAX_DROP + 1` frames. `WSFB_MAX_DROP=1` behaves like the old rule and is
used for comparison.

A line `Frame drop: late > <ms> ms, at most <n> in a row` is printed.

## 1. Model (Linux, before measuring)

A model of the policy with decode cost `d` and render cost `r` per frame
(300 frames at 30 FPS, ideal duration 10 s) reproduces the measurement above
with `d = 30 ms`, `r = 30 ms` (old rule: 13.53 s, 151 rendered). It predicts:

| `WSFB_MAX_DROP` | Elapsed | Rendered of 300 |
|---|---|---|
| 1 (old rule) | 13.53 s | 151 |
| 3 (default) | 11.31 s | 77 |
| 7 | 10.20 s | 40 |

The model ignores everything but `d` and `r`; the measured numbers will differ.

## 2. Build

```sh
cd /path/to/wsfb-player
git fetch origin && git checkout fix/frame-drop && git pull origin fix/frame-drop
make clean && make
V=/home/jun/short10.mp4        # 10 s, 302 frames
sudo -v
```

## 3. Measure (play to the end; text console, or add `-f` under X)

```sh
for n in 1 2 3 5 7; do
  echo "== WSFB_MAX_DROP=$n"
  sudo env WSFB_MAX_DROP=$n ./wsfb-player "$V" | egrep 'Frame drop|Total Processed|Rendered|Dropped|Total Elapsed|Actual'
done
echo "== WSFB_MAX_DROP=0 (no dropping)"
sudo env WSFB_MAX_DROP=0 ./wsfb-player "$V" | egrep 'Frame drop|Total Processed|Rendered|Dropped|Total Elapsed|Actual'
```

Check:

- `Total Processed` is always 302 (dropping does not change the decoding).
- `WSFB_MAX_DROP=1`: about 151 rendered / 151 dropped, as before (about 13.5 s).
- Larger values: `Total Elapsed` gets closer to 10 s, `Rendered` goes down.
- `WSFB_MAX_DROP=0`: nothing dropped, the slowest `Total Elapsed`.
- Look at the picture: with the default (3) the motion should look acceptable
  (not frozen), and a value that renders only every 8th frame will look choppy.

## 4. Fast machine / no regression

On a board that keeps up (for example the aarch64 Raspberry Pi playing the
same clip, or a small video), nothing should be dropped:
`Dropped Frames: 0` with the default settings, and the picture smooth.

## 5. Result template

```
Date / device / OS version:
WSFB_MAX_DROP=1: Elapsed=  Rendered=  Dropped=
WSFB_MAX_DROP=2:
WSFB_MAX_DROP=3 (default):
WSFB_MAX_DROP=5:
WSFB_MAX_DROP=7:
WSFB_MAX_DROP=0:
Picture quality (default):
Fast machine (4): Dropped=
```
