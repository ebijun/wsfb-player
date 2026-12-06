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

## 6. Results (Raspberry Pi 3 Model B, earmv7hf, 2026-12-06)

Build `0613c18`, `short10.mp4`.

| Check | Result |
|---|---|
| 2: normal playback | OK: `exit=0`, 302 frames, screen restored |
| 3: nonexistent file | OK: `Error: Could not open input file`, `exit=1` |
| 3: `/etc/passwd` (not a video) | OK in the build before this branch (`Could not open input file`, `exit=1`); not repeated |
| 4: allocation failure with `ulimit -v` | **The new checks were never reached** (see below) |

### Findings from `ulimit -v`

- With 20000 - 80000 KB the dynamic loader fails before `main()`
  (`Cannot map anonymous memory`, `Shared object "libavcodec.so.61" not found`).
- Around 160000 - 190000 KB the run either ends with the existing
  `Error: Could not open codec` or **crashes with SIGSEGV** (exit 139), depending
  on the limit and on the build. With `WSFB_THREADS=4`, 8 runs each at 168000
  and 170000 KB: `main` (`cd9ee8a`) 8 ok / 0 segv, this branch 0 ok / 8 segv, also
  when both binaries are run from `/tmp` (so the path is not the cause). With
  `WSFB_THREADS=1` both builds were fine at every limit tried.
- A core dump of the crash (build with `-g`) shows that it is **not in
  wsfb-player**: an FFmpeg frame worker thread, just started, calls
  `pthread_setname_np` -> `strdup` -> `malloc`; NetBSD libc's jemalloc fails
  while initializing the thread's cache and dies in `pthread_mutex_trylock`:

  ```
  #0 pthread_mutex_trylock  (libpthread)
  #1 je_arena_cache_bin_array_register  (libc)
  #2 tsd_tcache_data_init  (libc)
  ...
  #5 je_malloc_default  (libc)
  #6 strdup
  #7 pthread_setname_np  (libpthread)
  #8 frame_worker_thread  (libavcodec.so.61)
  ```

- The difference between `main` and this branch is therefore not a regression of
  the checks: the changed code does not touch this path, and the two binaries
  simply sit on different sides of a memory limit "cliff". The crash is a libc
  / thread-creation problem under address space exhaustion.

### Conclusion

- `ulimit -v` cannot exercise `avcodec_alloc_context3`, `sws_getContext`,
  `av_packet_alloc` or `av_frame_alloc` failing in `wsfb-player`: something else
  fails first (loader, FFmpeg, libc). Those paths are **not verified**; the
  condition and the cleanup were reviewed and compile cleanly.
- A definitive test would make one specific `malloc` call fail with an
  `LD_PRELOAD` shim; not done.
- Not reproduced elsewhere: only on the Raspberry Pi 3.

## 7. Forcing each failure with `eval/failshim.c`

`ulimit -v` cannot reach the new checks (section 6). `eval/failshim.c` is an
`LD_PRELOAD` library that makes **one** of the calls fail when `wsfb-player`
makes it, so each error path can be exercised on purpose. FFmpeg's libraries
call the same functions internally, so a failure is only armed after the
program reaches its own calls (after `avformat_find_stream_info()` for `ctx`,
`params`, `scaler`; after the program's `sws_getContext()` for `packet`, `frame`;
`avformat_find_stream_info()` calls `avcodec_open2()` and `libswscale` calls
`av_frame_alloc()` internally, and those calls must not fail). The shim
needs no FFmpeg headers. Its arming logic was checked on Linux with a mock
library that makes the same internal calls (they succeed, only the program's
own call fails). Two arming mistakes were found on the Raspberry Pi 3 and fixed
(`d28d647`, and `packet` / `frame` armed too early because of the internal
calls of `libswscale`).

### Build

```sh
cd /path/to/wsfb-player
cc -shared -fPIC -o /tmp/failshim.so eval/failshim.c
```

(On Linux `-ldl` may be needed; NetBSD has `dlsym` in libc.)

### Run (text console, or add `-f` under X)

```sh
V=/home/jun/short10.mp4
sudo -v
for f in ctx params scaler packet frame; do
  echo "== WSFB_FAIL=$f"
  sudo env LD_PRELOAD=/tmp/failshim.so WSFB_FAIL=$f ./wsfb-player "$V"
  echo "exit=$?"
done
```

`sudo env ...` is needed because `sudo` does not pass `LD_PRELOAD` on its own.

### Expected

| `WSFB_FAIL` | Messages | exit |
|---|---|---|
| `ctx` | `[failshim] failing ctx`, `Error: Could not allocate codec context` | 1 |
| `params` | `[failshim] failing params`, `Error: Could not copy codec parameters` | 1 |
| `scaler` | `[failshim] failing scaler`, `Error: Could not create the scaler (1280x720, pixel format ... -> ...)` | 1 |
| `packet` | `[failshim] failing packet`, `Error: Out of memory` | 1 |
| `frame` | `[failshim] failing frame`, `Error: Out of memory` | 1 |

For every row also check:

- no `Segmentation fault` and no core dump;
- the console / desktop is restored after the program exits (the screen was
  not left in graphics mode or black);
- without `WSFB_FAIL` (or with `WSFB_FAIL=none`) the playback is normal.

### Result template

```
Date / device / OS version:
ctx:     messages / exit / screen restored
params:
scaler:
packet:
frame:
none:    normal playback
```

## 8. Results with `failshim` (Raspberry Pi 3 Model B, earmv7hf, 2026-12-06)

| `WSFB_FAIL` | Build | Result |
|---|---|---|
| `ctx` | `d28d647` | OK: `[failshim] failing ctx`, `Error: Could not allocate codec context` |
| `params` | `d28d647` | OK: `Error: Could not copy codec parameters` |
| `scaler` | `d28d647` | OK: `Error: Could not create the scaler (1280x720, pixel format 0 -> 1920x1080)` |
| `packet` | `d28d647` | OK: `Error: Out of memory` |
| `frame` | `3341097` | OK: one `[failshim] failing frame`, `Error: Out of memory`, `exit=1`, screen restored |

- Two arming mistakes in the shim were found and fixed along the way
  (`d28d647`: internal `avcodec_open2()` of libavformat; `3341097`: internal
  `av_frame_alloc()` of libswscale). With the final shim all five paths were
  reached from `wsfb-player` itself.
- No crash in any of the runs; the screen was restored after the `frame` run
  (reported as "the screen is back to normal").
- Not checked: the exit status of `ctx`, `params`, `scaler` and `packet`
  individually (only `frame` printed `exit=1`; the other runs were piped
  through `tail`), the screen after each of those runs, and normal playback
  with the final build `3341097` (normal playback was OK with `0613c18`; the
  later commits only change files under `eval/`).
