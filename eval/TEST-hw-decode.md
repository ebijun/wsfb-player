# TEST: Raspberry Pi GPU による H.264 ハードウェアデコード (perf/hw-decode)

対象: Raspberry Pi (armv7 / aarch64 は userland 次第)。`misc/raspberrypi-userland` が入っていること。
実装: `hwdec.c` (OpenMAX IL: video_decode → video_scheduler → video_render)。
画面は dispmanx のレイヤーに出る。wscons のフレームバッファには書かない。

## 事前確認 (実施済み: rpi 3 armv7)

- `/dev/vchiq` があり、`vcgencmd codec_enabled H264` が `enabled`
- `hello_video` (userland 付属) で `test.h264` が全画面・コマ落ちなしで表示できた

## 1. ビルド

```
make clean
make
```

`raspberrypi-userland` が見つかると、ビルドのログに `-DWSFB_HWDEC` と
`ilclient.o ilcore.o` が出る。見つからないときは従来どおり (ハードウェア経路なし)。
無効にしたいときは `make WITH_HWDEC=no`。

ilclient のソースの場所が違うときは `make ILCLIENT=/path/to/hello_pi/libs/ilclient`。

エラーが出たら、そのまま貼ること。

## 2. 再生 (root)

```
WSFB_HWDEC=1 ./wsfb-player /path/to/720p.mp4
```

確認すること:

1. `Playing: ... (hardware decoder, WxH)` と出て、全画面で再生される
2. コマ落ちがなく、速度が正しい (動画の長さと `Total Elapsed` が一致する)
3. 16:9 以外の動画で、縦横比が保たれる (黒帯)。`WSFB_STRETCH=1` で全面に伸びる
4. 終了後にコンソールが元に戻る
5. 再生中に Ctrl-C で止まり、コンソールが元に戻る
6. mlterm-wscons を動かしたまま再生して、終了後に背景が残っている (フレームバッファに触らないため)
7. X が動いている状態でも `-f` なしで再生できる

## 3. 速度の比較

同じ動画で、CPU の負荷を `top` で見る。

```
WSFB_HWDEC=1 ./wsfb-player 720p.mp4      # GPU
./wsfb-player 720p.mp4                   # ソフトウェア (従来)
```

## 4. フォールバック

- H.264 以外 (例: MPEG-4, VP9) や 10bit の動画: メッセージが出て、ソフトウェアで再生される
- `WSFB_HWDEC` を付けない: これまでと同じ動作

## 結果

(実機の結果をここに記録する)
