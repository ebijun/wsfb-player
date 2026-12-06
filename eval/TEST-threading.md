# Test Procedure: Decoder Threading

Branch: `fix/codec-threading`

Previously the player set `thread_count = 4`, `FF_THREAD_FRAME | FF_THREAD_SLICE`
and `AV_CODEC_FLAG_LOW_DELAY`. FFmpeg disables frame threading when
`AV_CODEC_FLAG_LOW_DELAY` is set, so only slice threading remained, which does
little for H.264 streams that are not sliced. That likely explains why 4 threads
raised the Raspberry Pi 2 result only from 7.92 to 9.41 FPS (`RESULTS.md`).

Changes:

- `AV_CODEC_FLAG_LOW_DELAY` is no longer set (frame threading is available).
- `thread_count` is `0` (auto: one thread per CPU) instead of a fixed 4, so a
  single-core board such as the Raspberry Pi 1 / Zero does not run 4 threads.
- Two environment variables for benchmarking without rebuilding:
  `WSFB_THREADS=<n>` (0 = auto) and `WSFB_LOW_DELAY=1` (restores the old flag).
- A line `Decoder threads: <n> (frame|slice|frame+slice)` is printed so the
  threading FFmpeg really uses can be checked.

## 1. Build

```sh
cd /path/to/wsfb-player
git fetch origin && git checkout fix/codec-threading && git pull origin fix/codec-threading
make clean && make
V=/path/to/720p.mp4         # the benchmark video (H.264 1280x720 30 FPS)
sudo -v
```

## 2. Measure

Each run plays for 30 s and reports `Actual Speed` (rendered frames / elapsed).
Run on the text console (X stopped), or add `-f` under X.

```sh
run() {
  (sleep 30; sudo pkill -TERM wsfb-player) &
  sudo env "$@" ./wsfb-player "$V" | egrep 'Decoder threads|Actual Speed'
}
run WSFB_THREADS=1 WSFB_LOW_DELAY=1     # nearly the old single thread behaviour
run WSFB_THREADS=4 WSFB_LOW_DELAY=1     # the old default
run WSFB_THREADS=1
run WSFB_THREADS=2
run WSFB_THREADS=4
run WSFB_THREADS=0                      # new default (auto)
```

Check in the output:

- `WSFB_LOW_DELAY=1` runs show `slice` only (or one thread), the others show
  `frame` (or `frame+slice`).
- `Decoder threads` with `WSFB_THREADS=0` equals the number of CPUs of the board.

## 3. Expected

- On multi-core boards (Raspberry Pi 2 / 3 / 4, Wii U) the runs without
  `WSFB_LOW_DELAY` are faster than the ones with it.
- On single-core boards (Raspberry Pi 1 / Zero) auto reports 1 thread and is
  not slower than before.

## 4. Check for regressions

- Playback is smooth and the picture is correct (no tearing, no wrong order of
  frames) with the default settings.
- Ctrl+C / SIGTERM still exit promptly and the console / desktop is restored.
- Memory: frame threading holds several frames in flight. Check that a
  low-memory board does not start swapping (`vmstat 1` during playback).

## 5. Result template

```
Date / device / OS version / CPUs:
WSFB_THREADS=1 WSFB_LOW_DELAY=1 : Decoder threads=?  Actual Speed=?
WSFB_THREADS=4 WSFB_LOW_DELAY=1 : 
WSFB_THREADS=1                  : 
WSFB_THREADS=2                  : 
WSFB_THREADS=4                  : 
WSFB_THREADS=0 (default)        : 
Regressions (section 4):
```

## 6. Results

### Raspberry Pi 3 Model B Rev 1.2 (NetBSD/earmv7hf, 4 cores), 2026-12-06

Video `1000.mp4` (H.264 1280x720, 30 FPS), 30 s per run, one run each, build `096fa0b`.

| Run | `Decoder threads` | `Actual Speed` |
|---|---|---|
| `WSFB_THREADS=1 WSFB_LOW_DELAY=1` | 1 () | 6.42 FPS |
| `WSFB_THREADS=4 WSFB_LOW_DELAY=1` (old default) | 4 (slice) | 6.57 FPS |
| `WSFB_THREADS=1` | 1 () | 6.52 FPS |
| `WSFB_THREADS=2` | 2 (frame) | 7.66 FPS |
| `WSFB_THREADS=4` | 4 (frame) | **10.02 FPS** |
| `WSFB_THREADS=0` (new default, auto) | 5 (frame) | 9.56 FPS |

- Confirmed: with `AV_CODEC_FLAG_LOW_DELAY` the 4 threads were slice threads only
  and gave 6.57 vs 6.42 FPS with one thread (+2 %).
- Frame threading scales with the thread count: 2 threads +17 %, 4 threads +52 %
  over the old default.
- FFmpeg's auto mode chose 5 threads on 4 cores (CPUs + 1); 4 threads was
  slightly faster (10.02 vs 9.56 FPS). Each value is a single run, so this
  difference may be within noise (to be repeated).
- Repeated 3 times each (30 s, same video):

  | Run | Actual Speed (FPS) | Mean |
  |---|---|---|
  | `WSFB_THREADS=4` | 9.65, 9.66, 9.56 (and 10.02 above) | 9.72 |
  | `WSFB_THREADS=0` (auto, 5 threads) | 9.92, 9.66, 9.70 (and 9.56 above) | 9.71 |

  No difference between 4 and 5 threads: the earlier gap was noise, so the
  default stays at `thread_count = 0` (auto).
- Not yet measured: earmv6hf (single core), aarch64, Wii U, regressions (section 4).
