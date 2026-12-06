# Test Procedure: X Detection and Device Selection

Branch: `fix/detect-x-and-device`

Background: when X runs on the same display, X and `wsfb-player` write the same
framebuffer and the video is corrupted whenever an X client repaints (seen on
Wii U with an Eye of MATE animated GIF). The player now refuses to start while
an X server is running unless `-f` is given, and `WSFB_DEV` selects the device.

All commands below run as `jun` with `sudo` for the player. Prepare:

```sh
cd /usr/local/Github/wsfb-player
git fetch origin && git checkout fix/detect-x-and-device && git pull origin fix/detect-x-and-device
make clean && make
V=$(ls /home/jun/*611*)
sudo -v
```

## 1. Refuse to start under X (default)

With MATE running:

```sh
sudo ./wsfb-player "$V"; echo "exit=$?"
```

Expected: the error `an X server is running (display :0, pid ...)` and `exit=1`.
The screen is untouched (nothing drawn, no black screen).

## 2. Usage output

```sh
sudo ./wsfb-player
```

Expected: usage text showing `[-f]` and `WSFB_DEV`.

## 3. `-f` plays anyway

```sh
(sleep 10; sudo pkill -TERM wsfb-player) &
sudo ./wsfb-player -f "$V"
```

Expected: the warning `an X server is running (display :0)`, playback for about
10 s, then the desktop is repainted by `xrefresh` (see `TEST-restore-screen.md`).
Optionally show an animated GIF in Eye of MATE during playback and record
whether the video is corrupted (known limitation with `-f`).

## 4. `-f` with a pixel format argument

```sh
(sleep 5; sudo pkill -TERM wsfb-player) &
sudo ./wsfb-player -f "$V" bgr0
```

Expected: plays normally (argument order after `-f` is unchanged).

## 5. Without X (text console)

Log out of MATE, then on the console:

```sh
ls /tmp/.X*-lock
(sleep 10; sudo pkill -TERM wsfb-player) &
sudo ./wsfb-player "$V"
```

Expected: no refusal and no warning; normal playback and exit.

## 6. `WSFB_DEV`

```sh
sudo env WSFB_DEV=/dev/nonexistent ./wsfb-player "$V"; echo "exit=$?"
```

Expected (on the text console, or with `-f` under X): `Failed to open /dev/nonexistent (WSFB_DEV): No such file or directory` and a non-zero exit.

```sh
(sleep 10; sudo pkill -TERM wsfb-player) &
sudo env WSFB_DEV=/dev/ttyE0 ./wsfb-player "$V"
```

Expected: same behavior as without `WSFB_DEV`.

## 7. Open question (separate screen)

Does the corruption disappear when the player writes to another screen while X
stays on `ttyE0`? This needs a second wscons screen:

```sh
wsconscfg -g                   # list screens
sudo wsconscfg -t 80x25 1      # create ttyE1 if missing
```

Then, with X running on `ttyE0`:

```sh
sudo env WSFB_DEV=/dev/ttyE1 ./wsfb-player -f "$V"
```

Record whether the MATE desktop and the video interfere with each other.

## 8. Result template

```
Date / device / OS version:
1: OK / NG
2:
3: (corruption with GIF: yes / no)
4:
5:
6:
7: (optional)
```
