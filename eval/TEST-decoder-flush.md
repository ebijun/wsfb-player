# Test Procedure: Decoder Flush at End of File

Branch: `fix/decoder-flush`

Before this change the player never told the decoder that the input had ended
(`avcodec_send_packet(ctx, NULL)`), so frames still buffered inside the decoder
were lost. With frame threading (`WSFB_THREADS` > 1, now the default) the
decoder holds up to `threads - 1` frames, so the last few frames of every file
were not shown and not counted. A packet rejected with `AVERROR(EAGAIN)` was
also dropped instead of being sent again.

Changes (`wsfb_player.c`):

- The frame handling moved into `drain_frames()`.
- A packet refused with `EAGAIN` makes the player show the pending frames and
  then send the same packet again.
- At the end of the file (not after Ctrl+C / SIGTERM) a NULL packet is sent and
  the decoder is drained until `AVERROR_EOF`.

## 1. Build

```sh
cd /path/to/wsfb-player
git fetch origin && git checkout fix/decoder-flush && git pull origin fix/decoder-flush
make clean && make
V=/path/to/short.mp4        # a short H.264 file that plays to the end
sudo -v
```

## 2. Expected frame count

Count the video frames of the file, if `ffprobe` is available (with pkgsrc
FFmpeg 7 the commands are named `ffmpeg7` / `ffprobe7`):

```sh
ffprobe7 -v error -count_frames -select_streams v:0 \
  -show_entries stream=nb_read_frames -of csv=p=0 "$V"
```

## 3. Play to the end with different thread counts

On the text console (X stopped), or add `-f` under X. Let it finish by itself.

```sh
for t in 1 2 4; do
  echo "== WSFB_THREADS=$t"
  sudo env WSFB_THREADS=$t ./wsfb-player "$V" | egrep 'Decoder threads|Total Processed'
done
```

Expected:

- `Total Processed` is the same for every thread count and equals the frame
  count of the file (dropped frames are included in `Total Processed`). The
  count is not necessarily the nominal `duration * FPS` (for example 302 for a
  10 s clip cut with `-c copy`).
- On the previous build (`main`, for comparison) the count is lower by about
  `threads - 1` when `WSFB_THREADS` > 1.

## 4. Interrupted playback

```sh
(sleep 5; sudo pkill -TERM wsfb-player) &
sudo ./wsfb-player "$V"
```

Expected: exits promptly after about 5 s (no extra wait to flush), and the
console / desktop is restored as before.

## 5. Regression checks

- Normal playback and speed (`Actual Speed`) are the same as before.
- The last frames of the video are shown at the end of playback.
- A file without a video stream or an unreadable file still fails cleanly.

## 6. Notes

- The control flow (frames buffered in the decoder, `EAGAIN`, flush) was
  checked on Linux with a mock decoder with 3 frames of latency: 10 packets
  gave 7 frames before the flush and 10 after it. The `EAGAIN` path itself was
  not exercised by the mock, because frames are drained after every packet.
- Not built with FFmpeg and not run on hardware yet.

## 7. Result template

```
Date / device / OS version:
Frame count of the file:
WSFB_THREADS=1: Total Processed=
WSFB_THREADS=2: Total Processed=
WSFB_THREADS=4: Total Processed=
Interrupted playback:
Regressions:
```

## 8. Results

### Before the fix (baseline), Raspberry Pi 3 Model B (earmv7hf, 4 cores), 2026-12-06

Build `096fa0b` (`main`, no flush), `short10.mp4` = first 10 s of `1000.mp4`
(`ffmpeg -i 1000.mp4 -t 10 -c copy short10.mp4`), played to the end:

| `WSFB_THREADS` | `Decoder threads` | `Total Processed` |
|---|---|---|
| 1 | 1 | 300 |
| 2 | 2 (frame) | 299 |
| 4 | 4 (frame) | 297 |

The bug is reproduced: the frame count shrinks with the thread count. The
file's real frame count was not known at this point; the fixed build below
shows it is 302, so even one thread lost 2 frames (frames kept in the H.264
reorder buffer) and each extra frame thread lost one more.

### After the fix, same device and file (build `1a51860`)

| `WSFB_THREADS` | `Decoder threads` | `Total Processed` |
|---|---|---|
| 1 | 1 (none) | 302 |
| 2 | 2 (frame) | 302 |
| 4 | 4 (frame) | 302 |

- OK: the count no longer depends on the thread count, so all frames in the
  decoder are shown at the end. (The expected value 300 in section 3 was a wrong
  guess: `short10.mp4` cut with `-t 10 -c copy` has 302 frames, confirmed with
  `ffprobe7 -count_frames` (the pkgsrc command is `ffprobe7`): 302.)
- Interrupted playback: `pkill -TERM` after 5 s on the full video ended after
  4.84 s (`Total Processed: 89 frames`), no extra wait. OK.
- Not tested: regression checks (section 5) other than the above, and other
  boards.
