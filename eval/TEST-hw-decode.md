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

## 5. 終了時のクラッシュ (調査済み)

まれに (約 1/13) 再生の後、終了時に segfault した。バックトレースでは、落ちるスレッドは
`libvchiq_arm.so` 内部のワーカースレッドで、メインスレッドは
`ilclient_state_transition` (コンポーネントの後始末) の最中だった。
映像は最後まで出ている。userland (2017 年版) の競合と考えられる。

対策: 再生が終わったら後始末をせずに `_exit` する (`/dev/vchiq` を閉じると GPU 側で片付く)。
従来の後始末を通すには `WSFB_HWDEC_CLEAN=1`。

確認: 短い動画を 30 回連続で再生して、segfault (exit=139) が出ないこと。

```
for i in $(seq 1 30); do WSFB_HWDEC=1 ./wsfb-player short.mp4 >/dev/null 2>&1; echo "run $i exit=$?"; done
```

## 6. ハング (調査中)

20 秒の動画を連続再生して 6 回目に止まった。`gdb -p` では、メインスレッドが
`ilclient_get_input_buffer` で入力バッファを待ち続け、ほかのスレッドは GPU からの通知待ちだった。

推定: 入力バッファを 1 つ得てから `PortSettingsChanged` を確認する順序のため、
バッファ待ちの間にイベントが届くとデコーダが出力待ちになり、互いに待つ。
対策: ブロックしない取得に変え、待つ間もイベントを確認する。5 秒返らなければ
メッセージを出して終了する (永久に待たない)。

確認: 短い動画を 30 回連続で再生して、ハングも segfault も出ないこと。

## 7. 原因の特定 (raspberrypi-userland のバグ)

クラッシュ (約 4-8%) とハングの原因は、wsfb-player ではなく raspberrypi-userland の
`interface/vchiq_arm/vchiq_lib.c` にある。

- `alloc_msgbuf()` / `free_msgbuf()` は、メッセージ用バッファの空きリスト (`free_msgbufs`) を
  ファイル全体の `static VCOS_MUTEX_T vchiq_lib_mutex` で守る。
- このミューテックスは作られない。`vchiq_lib_init()` の中に同名の関数内 static があり、
  `vcos_mutex_create()` はそちらに対して呼ばれる。
- Linux ではゼロのミューテックスがそのまま有効なので、問題にならない。
  NetBSD の `pthread_mutex_lock` は先にマジック値 (0x33330003) を調べ、ゼロなら
  何もロックせずに `EINVAL` を返す (診断メッセージも出ない)。
- 結果として空きリストが保護されず、完了通知のスレッドと解放を行うスレッドが
  同時に触って、リストが壊れる。メッセージ数に比例して確率が上がる
  (1 フレームごとに渡す wsfb-player は、`hello_video` よりメッセージが約 10 倍多い)。

確認した事実:
- コアの空きリスト先頭 (`libvchiq_arm.so` + 0x8538) = 0x45057009 (壊れた値)。
  クラッシュは 2 回とも同じ値で、同じ命令 (+0x53a8)。
- ミューテックス (+0x851c, 28 バイト) は全部 0。作られた別のミューテックスにはマジック値がある。
- 試験プログラム: ゼロの `pthread_mutex_t` に対して `pthread_mutex_lock` = 22 (EINVAL)。
- `hello_video` は 50 回問題なし (メッセージが少ない)。

対策: `vchiq_lib_init()` 内の `static VCOS_MUTEX_T vchiq_lib_mutex;` を削除する
(ファイル全体の変数が `vcos_mutex_create` される)。pkgsrc のパッチ、upstream への報告の候補。

## 結果

(実機の結果をここに記録する)
