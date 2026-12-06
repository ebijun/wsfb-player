# Test Procedure: Repaint the X Desktop on Exit

Branch: `fix/restore-screen-on-exit`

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
git checkout main && git pull origin main && make clean && make && cp wsfb-player /tmp/wsfb-player.main
git checkout fix/restore-screen-on-exit && git pull origin fix/restore-screen-on-exit && make clean && make
```

`/tmp/wsfb-player.main` is the unfixed build, used as the baseline.

## 2. Preparation

- Start MATE and open several windows so that loss of the desktop is obvious.
- `xrefresh` must be installed (`pkgin install xrefresh`).
- Run the player as root from an xterm / MATE terminal (it opens `/dev/ttyE0`).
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
./wsfb-player /path/to/short.mp4
```

| # | Action | Expected result |
|---|---|---|
| A | Let playback run to the end | The whole desktop is repainted (no black screen), no message printed |
| B | Press Ctrl+C during playback | Same as A |
| C | During playback, run `pkill -TERM wsfb-player` from another terminal (ssh / tmux) | Same as A |
| D | Without X, run on the text console (`ttyE0`) and exit | No X-related message; console behaves as before |
| E | Run from a root shell (no `sudo`, `XAUTHORITY` unset) | Same as A |
| F | Set `XAUTHORITY=/nonexistent` and run | The desktop stays black and the player prints an `xrefresh` command; running that command as printed restores the desktop only if the path is valid |

A-C, E and F are performed under X. D is performed on a text console.

## 5. Regression checks

- `Actual Speed` (FPS) printed at exit is not significantly different from the
  `main` build. The framebuffer is copied only once at startup.
- The player can be run twice in a row without errors.

## 6. Known limitations (not failures)

- Corruption *during* playback (for example an Eye of MATE GIF repainting over
  the video) is not addressed here; it is tracked separately in `PLAN.md` section 6.
- Behavior on the text console (D) has not been checked on hardware yet.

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
