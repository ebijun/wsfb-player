# Test Procedure: Keep the Aspect Ratio

Branch: `fix/keep-aspect`

The player used to scale the video to the whole framebuffer, stretching it
when the aspect ratios differ. It now fits the picture into the screen keeping
the display aspect ratio (including the stream's sample aspect ratio),
centers it and leaves black bars. Because fewer pixels are converted, the
conversion (`sws_scale`) also gets cheaper when there are bars.

- `fit_rect()` computes the destination rectangle (`dw`, `dh`, `dx`, `dy`).
- `sws_scale` writes to `map + dy * stride + dx * 4`; the screen is cleared
  once at startup so the bars are black.
- `WSFB_STRETCH=1` restores the old behavior (stretch to the full screen).
- A line `Display: <w>x<h> at (<x>,<y>) on a <W>x<H> screen` is printed.

## 1. Build

```sh
cd /path/to/wsfb-player
git fetch origin && git checkout fix/keep-aspect && git pull origin fix/keep-aspect
make clean && make
sudo -v
```

## 2. Rectangle calculation (checked on Linux)

`fit_rect()` was checked with these cases (screen, video, expected rectangle):

| Screen | Video (SAR) | Result |
|---|---|---|
| 1280x720 | 1280x720 | 1280x720 at (0,0) |
| 1920x1080 | 1280x720 | 1920x1080 at (0,0) |
| 640x480 | 1280x720 | 640x360 at (0,60) |
| 1280x720 | 640x480 | 960x720 at (160,0) |
| 1280x720 | 854x480 | 1280x719 at (0,0) |
| 1280x720 | 720x1280 | 405x720 at (437,0) |
| 1280x720 | 720x480 (SAR 32:27) | 1280x720 at (0,0) |
| 1280x720 | 720x480 (SAR 1:1) | 1080x720 at (100,0) |
| 1280x1024 | 1280x720 | 1280x720 at (0,152) |

## 3. Same aspect ratio as the screen (no change)

Screen 16:9, video 1280x720 (for example `1000.mp4` on a 16:9 display):

```sh
(sleep 10; sudo pkill -TERM wsfb-player) &
sudo ./wsfb-player "$V"
```

Expected: `Display:` shows the full screen at `(0,0)`; the picture fills the
screen as before, speed (`Actual Speed`) unchanged.

## 4. Different aspect ratio (bars)

Use a 4:3 video on a 16:9 screen (or a 16:9 video on a 4:3 / 5:4 screen).
A 4:3 clip can be made from the test video:

```sh
ffmpeg7 -i "$V" -t 10 -vf "scale=640:480,setsar=1" -c:v libx264 /home/jun/clip43.mp4
```

```sh
sudo ./wsfb-player /home/jun/clip43.mp4
```

Expected:

- `Display:` shows a centered rectangle (for example `960x720 at (160,0)` on 1280x720).
- The picture is not stretched (circles stay round) and the bars are black
  (no leftover desktop or console text).
- On exit the desktop / console is restored as before (see `TEST-restore-screen.md`).

## 5. Stretch mode

```sh
sudo env WSFB_STRETCH=1 ./wsfb-player /home/jun/clip43.mp4
```

Expected: the old behavior: stretched to the whole screen, `Display:` shows
the full screen at `(0,0)`, no clearing of the screen.

## 6. Regression checks

- Interrupt with Ctrl+C / `pkill`: exits promptly and the screen is restored.
- `Total Processed` for a full playback is unchanged (see `TEST-decoder-flush.md`).
- Check the screen edges: no garbage in the bars, no writes outside the
  picture (compare the corners with a black screen).

## 7. Result template

```
Date / device / OS version / screen size:
3 (same ratio):    Display line, picture OK / NG, Actual Speed
4 (different):     Display line, bars black, not stretched OK / NG
5 (WSFB_STRETCH=1):
6:
```

## 8. Results

### Raspberry Pi 3 Model B (earmv7hf), screen 1920x1280 (stride 10240), 2026-12-06

Build `54ac56b`.

| Video | Aspect | `Display:` line | Result |
|---|---|---|---|
| `clip43.mp4` 640x480 | 4:3 | `1706x1280 at (107,0) on a 1920x1280 screen` | OK: not stretched, black bars at the sides are completely black |
| `short10.mp4` 1280x720 | 16:9 | `1920x1080 at (0,100) on a 1920x1280 screen` | OK: bars above and below (reported together with the 4:3 clip: "bars are black and the picture is not stretched") |

- Both rectangles match the calculation (4:3: `1280 * 4/3 = 1706.7`, 16:9:
  `1920 * 9/16 = 1080`).
- `Actual Speed`: 12.73 FPS for the letterboxed 4:3 clip (single run); the
  previous build, which stretched it, gave about 11.2 - 11.3 FPS.
  `Total Processed` for `short10.mp4` is 302 as before.
- `WSFB_STRETCH=1` with `clip43.mp4`: OK, `Display: 1920x1280 at (0,0) on a
  1920x1280 screen` (stretched to the whole screen as before), 11.09 FPS. This is
  slower than the letterboxed run of the same clip (12.73 FPS, single runs)
  because more pixels are converted.
- Interrupted playback: `pkill -TERM` after 5 s ended after 4.83 s
  (`Total Processed: 119 frames`), letterboxed 1706x1280 output. OK.
- Not tested: Ctrl+C, whether the console / desktop was restored after the
  interrupted run (not reported), a screen with the same aspect ratio as the
  video, and the Wii U.
