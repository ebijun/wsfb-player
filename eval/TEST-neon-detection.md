# Test Procedure: `-mfpu=neon` Detection in the Makefile

Branch: `fix/neon-detection`

The old `Makefile` used `uname -m`, which on NetBSD returns the *machine*
(`evbarm`) for every ARM board, aarch64 and ARMv6 included, and added
`-mfpu=neon` for `evbarm`. aarch64 has no `-mfpu` option and the ARM1176 of
the Raspberry Pi 1 / Zero has no NEON unit. The `Makefile` now uses
`uname -p` (the CPU architecture) and adds `-mfpu=neon` only for `earmv7hf`
(and `earmv7hfeb`). `make WSFB_ARCH=<arch>` overrides the detection.

## 1. Check what the machine reports

```sh
uname -m
uname -p
```

Record both values.

## 2. Check the flags without building

```sh
cd /usr/local/Github/wsfb-player
git fetch origin && git checkout fix/neon-detection && git pull origin fix/neon-detection
make -V WSFB_ARCH
make -V CFLAGS
```

Expected `CFLAGS`:

| `uname -p` | `-mfpu=neon` in `CFLAGS` |
|---|---|
| `earmv7hf` (Raspberry Pi 2 / 3 32-bit) | yes |
| `earmv6hf` (Raspberry Pi 1 / Zero) | no |
| `aarch64` | no |
| `powerpc` (Wii U), `amd64`, others | no |

## 3. Override

```sh
make -V CFLAGS WSFB_ARCH=earmv7hf     # contains -mfpu=neon
make -V CFLAGS WSFB_ARCH=aarch64      # does not
```

## 4. Build and play

```sh
make clean && make
V=$(ls /home/jun/*611*)
sudo -v
(sleep 10; sudo pkill -TERM wsfb-player) &
sudo ./wsfb-player "$V"          # text console; add -f under X
```

Expected: builds without warnings about `-mfpu`, plays and exits normally.
On `earmv6hf` it must not die with an illegal instruction.

## 5. Result template

```
Date / device / OS version:
uname -m = ?   uname -p = ?
2: CFLAGS = ...
3: OK / NG
4: OK / NG (build output, behavior)
```

Only the machines you have need to be tested; record the others as "not tested".
