# Test Procedure: Restore Screen Contents on Exit

Branch: `fix/restore-screen-on-exit`

Verifies that `wsfb-player` restores the screen contents at exit instead of
clearing the framebuffer to black. The problem was reported on NetBSD/evbppc
(Nintendo Wii U) with the MATE desktop running on `ttyE0`: after playback the
screen stayed black until the mouse pointer passed over it.

## 1. Build

```sh
cd /usr/local/Github/wsfb-player
git fetch origin
git checkout main && make clean && make && cp wsfb-player /tmp/wsfb-player.main
git checkout fix/restore-screen-on-exit && make clean && make
```

`/tmp/wsfb-player.main` is the unfixed build, used as the baseline.

## 2. Preparation

- Start MATE and open several windows so that loss of the desktop is obvious.
- Run the player as root from an xterm / MATE terminal (it opens `/dev/ttyE0`).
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
| A | Let playback run to the end | The desktop from before playback is shown again (no black screen) |
| B | Press Ctrl+C during playback | Same as A |
| C | During playback, run `pkill -TERM wsfb-player` from another terminal (ssh / tmux) | Same as A |
| D | Without X, run on the text console (`ttyE0`) and exit | Console text is displayed as before |

A-C are performed under X. D is performed on a text console.

## 5. Regression checks

- `Actual Speed` (FPS) printed at exit is not significantly different from the
  `main` build. The framebuffer is copied only once at startup.
- The player can be run twice in a row without errors.

## 6. Known limitations (not failures)

- Content that X draws during playback (for example an Eye of MATE GIF) is
  replaced by the pre-playback snapshot at exit.
  This is addressed by the X-detection fix, which is tracked separately in `PLAN.md` section 6.
- Behavior on the text console (D) has not been checked on hardware yet.

## 7. Result template

```
Date / device / OS version:
A: OK / NG (what was seen)
B:
C:
D:
FPS: main = ?? / branch = ??
```
