# Test Procedure: Reject Non-32bpp Framebuffers

Branch: `fix/check-fb-depth`

The player always converts frames to a 4 byte/pixel format (`bgr0`, `rgb0`,
`0rgb`) and writes them with the framebuffer stride. On a display that is not
32 bpp (for example 16 bpp), `sws_scale()` wrote past the end of the mapped
framebuffer. The player now checks the depth and stride right after
`WSDISPLAYIO_GINFO` / `WSDISPLAYIO_LINEBYTES`, before the display mode is
changed, and exits with an error if `depth != 32` or `stride < width * 4`.

## 1. Build

```sh
cd /usr/local/Github/wsfb-player
git fetch origin && git checkout fix/check-fb-depth && git pull origin fix/check-fb-depth
make clean && make
V=$(ls /home/jun/*611*)
sudo -v
```

## 2. No regression on a 32bpp display (Wii U)

On the text console (X stopped):

```sh
(sleep 10; sudo pkill -TERM wsfb-player) &
sudo ./wsfb-player "$V"
```

Expected: plays normally for about 10 s and exits, no "Unsupported
framebuffer" message. The `Playing:` line shows `stride=5120` for 1280x720.

Under X, the same with `-f` (see `TEST-detect-x.md`) must also behave as before.

## 3. Rejection on a non-32bpp display

Needs a display that is not 32 bpp (the Wii U is 32 bpp, so this cannot be
reproduced there). Candidates: a 16 bpp wscons console (for example a
machine or emulator whose console runs at 16 bpp), or any framebuffer whose
`WSDISPLAYIO_LINEBYTES` is smaller than `width * 4`.

```sh
sudo ./wsfb-player /path/to/video.mp4; echo "exit=$?"
```

Expected:

- `Unsupported framebuffer: <w>x<h>, depth <n> bpp, stride <s> bytes (only 32 bpp is supported)` and `exit=1`.
- The console is left unchanged: no black screen, no stuck graphics mode, no crash.

If no such display is available, record the result as "not tested". The
condition itself was checked on Linux with these cases:

| depth | width | stride | rejected |
|---|---|---|---|
| 32 | 1280 | 5120 | no |
| 32 | 1280 | 5376 (padded) | no |
| 16 | 1280 | 2560 | yes |
| 24 | 1280 | 3840 | yes |
| 32 | 1280 | 5000 (< width * 4) | yes |

Note: a driver that reports `depth` 24 for a 4 byte/pixel framebuffer is
rejected too. If that happens, the message shows the reported values; please
report them so the check can be relaxed.

## 4. Result template

```
Date / device / OS version:
2: OK / NG
3: OK / NG / not tested (device, reported depth and stride)
```

## 5. Results (Wii U, 2026-12-06)

Build: branch `fix/check-fb-depth` at `6965015`.

| # | Result |
|---|---|
| 2 | OK: on the text console (32 bpp) the video played and exited normally, no "Unsupported framebuffer" message. The `-f` run under X was not repeated. |
| 3 | Not tested: no non-32bpp display was available. Only the condition was checked, on Linux (table in section 3). |
