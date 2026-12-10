# Test: keep the screen of a program that is already in DUMBFB mode

Branch: `fix/keep-previous-display-mode`

## Problem

Running `wsfb-player` on a screen where `mlterm-wscons` (wscons / framebuffer version)
is drawing, with a background picture, made the background disappear: afterwards the
kernel's text console was shown instead of the mlterm-wscons window.

mlterm-wscons draws in `WSDISPLAYIO_MODE_DUMBFB` itself. The player used to switch to
`WSDISPLAYIO_MODE_EMUL` on exit, and that makes the kernel redraw its own text
console over whatever was on the screen.

## Change

- At start the player asks for the current mode (`WSDISPLAYIO_GMODE`).
- If it is already `DUMBFB`, the player keeps a copy of the screen (the memory is read
  once), does not switch the mode, and prints
  `The screen is already in DUMBFB mode (another program draws on it): it is restored on exit`.
- On exit (end of the video, Ctrl-C, SIGTERM, or an error) it writes the copy back and
  leaves the mode as it found it.
- In every other case (the usual text console, mode `EMUL`) nothing changes: the mode is
  set to `DUMBFB` and back to `EMUL`, and the screen is cleared to black.

Limitation: while the video plays, anything mlterm-wscons draws on its own (cursor blink,
new output) goes into the same memory; the copy taken at the start is written back at
the end, so such drawing made during playback is lost.

## Test (machine where mlterm-wscons runs with a background picture)

Build: `git fetch origin && git checkout fix/keep-previous-display-mode && git pull origin fix/keep-previous-display-mode && make clean && make`

Run the commands inside the mlterm-wscons window (not through ssh or X).

1. **Normal play.** `./wsfb-player /path/to/short.mp4` (`sudo` if the device needs it).
   - The first line shows `The screen is already in DUMBFB mode ...`.
   - After the video ends the mlterm-wscons window with its background picture is back, not the
     text console.
2. **Ctrl-C** during the video: the mlterm-wscons window and background come back.
3. **Twice in a row**: run step 1 two times; both times the window comes back.
4. **Keyboard**: after each run you can type in mlterm-wscons as before; the cursor and the
   text that was on the screen before the run are all there.
5. **Output of the player**: `Rendered Frames` and `Convert` look the same as before the
   change (the copy is taken once at the start, not per frame).
6. **No regression on the text console**: from a plain console (no mlterm-wscons, no X) run the
   player. There is no `already in DUMBFB` line, the screen is black at the end and the
   text console is back (as in `TEST-restore-screen.md`).
7. (If a machine with X is at hand) with X running, `-f` still behaves as in
   `TEST-restore-screen.md` (xrefresh on exit): X leaves the mode at `EMUL`, so this path is
   unchanged.

Please report for each step: OK / what was seen.

### Result (build `8b7aff5`), 2026-12-10

Run with mlterm-wscons and its background picture: works, the window and the
background are kept after the player exits. Details per step were not reported one by one.
