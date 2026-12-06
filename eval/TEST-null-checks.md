# Test Procedure: NULL / Error Checks After Allocation

Branch: `fix/null-checks`

`avcodec_alloc_context3()`, `avcodec_parameters_to_context()`,
`sws_getContext()`, `av_packet_alloc()` and `av_frame_alloc()` were used
without checking their results, so an out-of-memory condition or a pixel
format that `swscale` cannot convert crashed the player (NULL dereference,
and the console was left in `DUMBFB` mode).

Changes (`wsfb_player.c`):

- Every one of these calls is checked; on failure an error message is printed.
- The cleanup moved to a single `out:` label in `main()` (also used by the
  existing `avcodec_open2()` failure). The pointers start as `NULL`, and
  `sws_freeContext`, `av_frame_free`, `av_packet_free` and
  `avcodec_free_context` accept `NULL`, so a partial setup is released
  correctly, the framebuffer is restored and the console returns to text mode.
- The exit status is 1 on these errors and 0 after a normal playback.

## 1. Build

```sh
cd /path/to/wsfb-player
git fetch origin && git checkout fix/null-checks && git pull origin fix/null-checks
make clean && make
V=/path/to/short.mp4
sudo -v
```

## 2. No regression in normal playback

```sh
sudo ./wsfb-player "$V"; echo "exit=$?"
```

Expected: plays as before, the screen is restored after exit and `exit=0`.
Also check an interrupted run: `(sleep 5; sudo pkill -TERM wsfb-player) &`
followed by the command above: ends after about 5 s with `exit=0`.

## 3. Existing error paths still work

```sh
sudo ./wsfb-player /nonexistent.mp4; echo "exit=$?"     # open error, exit=1
sudo ./wsfb-player /etc/passwd; echo "exit=$?"          # not a video, exit=1
```

Expected: an error message, `exit=1`, the console is not left in graphics mode.

## 4. Allocation failure (best effort)

These paths are hard to trigger on purpose. Limiting the address space makes
the allocations fail:

```sh
for m in 20000 40000 80000 160000; do
  echo "== ulimit -v $m (KB)"
  ( ulimit -v $m; sudo ./wsfb-player "$V" ) ; echo "exit=$?"
done
```

(`sudo` starts a new process; if the limit does not reach it, use
`sudo sh -c "ulimit -v $m; exec ./wsfb-player '$V'"`.)

Expected: for the smaller limits an error message such as `Error: Out of memory`
or `Could not allocate codec context` and `exit=1`, **not** a crash (no
`Segmentation fault`, no core dump) and the console stays usable. FFmpeg itself
may also fail in its own way (an error from `avcodec_open2`, or a crash inside
FFmpeg); record what happens.

## 5. Result template

```
Date / device / OS version:
2: OK / NG
3: OK / NG
4: limit -> message / exit status / crash
```
