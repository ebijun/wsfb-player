# Test Procedure: Repaint the X Desktop on Exit

Branch: `fix/restore-screen-on-exit` (merged into `main`)

> Since `fix/detect-x-and-device`, the player **refuses to start while an X
> server is running** unless `-f` is given. All runs below that are performed
> under X therefore use `-f`. The baseline must be built from the commit before
> that change (`80f7367`), which does not have the check.

Verifies that `wsfb-player` makes a running X server repaint the desktop at
exit. The problem was reported on NetBSD/evbppc (Nintendo Wii U) with the MATE
desktop running on `ttyE0`: after playback the screen stayed black until the
mouse pointer passed over it.

Saving and restoring the framebuffer did not help (X only repaints damaged
regions and does not notice the direct writes), but running `xrefresh`
restored the whole desktop. The player now detects X through
`/tmp/.X<n>-lock` and runs `xrefresh` at exit.

## 1. Build

```sh
cd /usr/local/Github/wsfb-player
git fetch origin
git checkout 80f7367 && make clean && make && cp wsfb-player /tmp/wsfb-player.main   # baseline (no restore, no X check)
git checkout main && git pull origin main && make clean && make
```

`/tmp/wsfb-player.main` is the unfixed build (commit `80f7367`), used as the baseline.
`git checkout 80f7367` leaves a detached HEAD; `git checkout main` returns to the branch.

## 2. Preparation

- Start MATE and open several windows so that loss of the desktop is obvious.
- `xrefresh` must be installed (`pkgin install xrefresh`).
- Run the player as root (or with `sudo`) from an xterm / MATE terminal (it opens `/dev/ttyE0`).
  The player finds the X authority file from the X server's `-auth <file>`
  argument (`ps -ww -o args= -p $(cat /tmp/.X0-lock)`), so it works from a root
  shell, with `sudo`, or with `su`. `XAUTHORITY`, if set, takes precedence.
- Prepare a short video that can be played to the end: `/path/to/short.mp4`.

## 3. Baseline (unfixed `main` build)

```sh
/tmp/wsfb-player.main /path/to/short.mp4
```

Expected (bug reproduced): after exit the screen is black, and only regions
the mouse pointer passes over are redrawn.

## 4. Fixed build

```sh
sudo ./wsfb-player -f /path/to/short.mp4
```

| # | Action | Expected result |
|---|---|---|
| A | Let playback run to the end | The whole desktop is repainted (no black screen), no message printed |
| B | Press Ctrl+C during playback | Same as A |
| C | During playback, run `sudo pkill -TERM wsfb-player` from another terminal (ssh / tmux), or start it as `(sleep 10; sudo pkill -TERM wsfb-player) &` beforehand | Same as A |
| D | Without X, run on the text console (`ttyE0`) **without** `-f` and exit | No X-related message; console behaves as before |
| E | Run from a root shell (no `sudo`, `XAUTHORITY` unset): `./wsfb-player -f ...` | Same as A |
| F | `sudo env XAUTHORITY=/nonexistent ./wsfb-player -f ...` | The desktop stays black and the player prints an `xrefresh` command; running that command as printed restores the desktop only if the path is valid |

A-C, E and F are performed under X. D is performed on a text console.

## 5. Regression checks

- `Actual Speed` (FPS) printed at exit is not significantly different from the
  baseline build.
- The player can be run twice in a row without errors.

## 6. Known limitations (not failures)

- Corruption *during* playback (for example an Eye of MATE GIF repainting over
  the video) is not addressed here; it is tracked separately in `PLAN.md` section 6.

## 7. Result template

```
Date / device / OS version:
A: OK / NG (what was seen)
B:
C:
D:
E:
F:
FPS: main = ?? / branch = ??
```

## 8. If the desktop stays black although no message is printed

`xrefresh` succeeded but the repaint did not take effect. The player waits
before running it and the timing can be tuned without rebuilding:

```sh
WSFB_REFRESH_DELAY_MS=1000 ./wsfb-player /path/to/short.mp4   # default: 300
WSFB_REFRESH_COUNT=2       ./wsfb-player /path/to/short.mp4   # default: 1
```

Record the smallest delay / count that restores the whole desktop in the
result template.

## 9. Test Results (Wii U, 2026-12-06)

Device: Nintendo Wii U (NetBSD/evbppc), MATE desktop on `ttyE0`, X started with `-auth /home/jun/.serverauth.*`.
Build: branch `fix/restore-screen-on-exit` at `c7396da` (default `WSFB_REFRESH_DELAY_MS=300`, `WSFB_REFRESH_COUNT=1`).

| # | Result |
|---|---|
| A | OK: whole desktop repainted after playback to the end |
| B | OK: Ctrl+C (via `sudo`) exited and the whole desktop was repainted |
| C | OK: SIGTERM after 10 s (via `sudo`) exited and the whole desktop was repainted |
| D | OK: on the text console without X, no X-related message and normal exit |
| E | OK: run from a root shell without `sudo` (X authority taken from the server's `-auth`) |
| F | OK: with `XAUTHORITY=/nonexistent` the desktop stayed black, the fallback message was printed, and running `DISPLAY=:0 xrefresh` by hand restored it |

FPS: about 12.2-12.9 FPS, same as the baseline build (12.3 FPS).

### History

1. Saving the framebuffer at startup and copying it back at exit did not help: X does not notice the direct writes and repaints only damaged regions (title bar and mouse pointer area).
2. Running `xrefresh` by hand after the player exited restored the whole desktop.
3. Running `xrefresh` automatically right after leaving DUMBFB mode exited successfully but the desktop stayed black.
4. Waiting 300 ms before `xrefresh` fixed it. Shorter delays have not been tried.

## 10. Intermittent partial repaint on the Wii U (2026-12-06)

With the earlier default (`xrefresh`, once, 300 ms after leaving DUMBFB mode) the
desktop came back completely in the tests of section 9, but later only the MATE menu
and the mouse pointer area were repainted after `-f` playback of `short10.mp4`.

| setting | result |
|---|---|
| default (1 time, 300 ms) | partial (once), full (once) |
| `WSFB_REFRESH_DELAY_MS=1000` | partial |
| `WSFB_REFRESH_COUNT=2` | full |
| `WSFB_REFRESH_COUNT=3` | full (first run), partial (second run) |

Neither the delay nor the count decides the result: it varies from run to run.

Change: `xrefresh -black` is run instead of a plain `xrefresh` (`WSFB_REFRESH_SOLID=0`
restores the plain form). The idea is that with a solid window X itself paints the
whole screen, so no stale video can stay where the clients do not repaint; the
clients then repaint over the black. This is a hypothesis, not yet confirmed.

### Test (Wii U, X / MATE running)

Run each form 5 times; after each run write down whether the desktop came back
completely, partly, or not at all, and whether a black screen was visible for long:

```sh
for i in 1 2 3 4 5; do sudo ./wsfb-player -f /home/jun/short10.mp4 >/dev/null 2>&1; echo "run $i done"; sleep 5; done
for i in 1 2 3 4 5; do sudo env WSFB_REFRESH_SOLID=0 ./wsfb-player -f /home/jun/short10.mp4 >/dev/null 2>&1; echo "plain run $i done"; sleep 5; done
```

Expected: the first loop (`-black`) gives a complete desktop all 5 times.

### Result

(to be filled in)
