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

## 5-6. 終了時のクラッシュとハング (原因は 7 節)

約 1/10 の確率で、再生中・終了時に segfault し、まれに入力バッファの待ちで止まった。
いずれも `libvchiq_arm` の空きバッファリストの破壊が原因 (7 節)。後始末を省く、
バッチ (hello_video と同じ詰め方) にする、などの回避策は試したが効かなかった。
ライブラリを直した後は不要になり、コードから外した。
残したもの: 入力バッファの待ちをブロックしない形にし、5 秒返らなければエラーで終了する。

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

### 速度と動作 (RPi 3, earmv7hf, 1280x720 H.264 30 FPS)

- 全画面で表示され、コマ落ちなし。終了後にコンソールが戻る。
- `top`: wsfb-player の CPU 使用率 0.15-0.29 % (全体の 97.8 % がアイドル)。
  ソフトウェア経路は 4 コアほぼ全部を使って 30 FPS だった。
- X (MATE) が動いたまま `-f` なしで再生できる。

### 安定性

| 条件 | 結果 |
|---|---|
| 修正前の userland, 約 35 回 | segfault 2-3 回、ハング 1 回 |
| 修正前, 10 秒の動画 100 回 | 4 回目で segfault |
| `hello_video` (元のサンプル), 50 回 | 異常なし (メッセージが少ない) |
| userland に修正を入れた後、既定動作で 100 回 | 異常なし |
| 同、`WSFB_HWDEC_CLEAN=1` (後始末あり) で 100 回 | 異常なし |
| 整理後の最終コード (7427bcf, 後始末あり・既定) で 100 回 | 異常なし |
| pkgsrc のパッチファイル (skrll の既存ハンクとまとめた版) から展開し直してビルドした userland で 100 回 | 異常なし |

### 実機の確認 (RPi 3, MATE 上)

- 4:3 の動画 (640x480): 中央に 4:3 で表示され、終了後に正常終了。
  ただし左右には MATE の画面が見えた (映像の層は映像の部分しか覆わない)。
  → 映像の 1 つ下に、全画面の黒い層 (dispmanx) を足した。`WSFB_STRETCH=1` では作らない。
- 再生中の Ctrl-C: 約 2 秒で止まり、MATE の画面が戻る。
- `WSFB_STRETCH=1`: 4:3 (v43.mp4) も 16:9 (short10.mp4) も、全画面に表示され、問題なし。
- mlterm-wscons を動かしたままの再生: 問題なし。
- 黒い層 (6a5ac1a) を入れたビルド: dispmanx の API でエラーなくビルドでき、警告も出ない。
  コンソール (X なし) で 4:3 を再生して、終了後に正しく復帰した。
- 長い動画 (`1000.mp4`, 約 4 分) の通し再生: 7276 パケット、242.49 秒で最後まで再生 (黒い層を足す前のビルド)。

### 未確認 (実機で確認する)

- 黒い背景の層で、4:3 の動画の左右が黒になること (MATE 上とコンソール)

## 9. 連続再生中の停止 (earmv7hf、RPi 3、旧ファームウェア 2024-12-05)

`sudo env WSFB_HWDEC=1 wsfb-player -f "$i"` を `for i in *.mp4` で回すスクリプトで、
ある動画 (1280x720、H.264 Main、30 fps、5 分 30 秒、AAC 付き) の再生中に止まった。
プロセスは `Il` (待機) のまま 9 分以上残り、CPU は 6 秒しか使っていなかった。

- ログ: `hwdec: the decoder returns no buffer for 5 s (settings_changed=1): stalled` が 2 回
  (1 回目は再生中の `feed()`、2 回目は終了処理の EOS 送信の `get_buffer()`)、
  `hwdec: error while decoding (-1)`。5 秒の見張りは設計どおりに働いた。
- gdb の `thread apply all bt`: メインスレッドは `hwdec_play` → `ilclient_flush_tunnels` →
  `ilclient_wait_for_event` (待ち時間の上限なし) で待っていた。ほかのスレッドは vchiq や
  OpenMAX の通常の待ちで、ライブラリ内のデッドロックの形跡はなし。GPU が応答しない状態。
- 標準出力をファイルに向けると、`Playing:` の行はプロセスの終了まで書かれない
  (バッファリング)。止まった動画の行がログになかったのはこのため。
- 止まった原因 (GPU 側で入力が詰まった理由) は未確定。動画自体に変わった点はない。
  再現するかどうかを、同じ動画の繰り返し再生で確認する (下の手順)。

対策 (このブランチ):
- 終了処理に 20 秒の見張り (`alarm`) を付け、応答がなければメッセージを出して `_exit(3)`。
  連続再生のスクリプトが止まらないようにする。
- 標準出力を行バッファにする (ログがリアルタイムに読める)。

確認手順:
1. 止まった動画を同じスクリプトの呼び方で 10 回再生し、毎回最後まで再生できるかを見る。
   `for i in 1 2 3 4 5 6 7 8 9 10; do sudo env WSFB_HWDEC=1 wsfb-player FILE >> log 2>&1; echo "run $i exit=$?" >> log; done`
2. 止まったら、`log` に `stalled` が出た時刻と、再生開始からの経過時間を記録する
   (同じ位置なら動画のデータ、毎回違えば GPU 側)。
3. 止まった場合、20 秒後に `teardown timeout` で終了し、次の実行が正常に始まるか、
   画面 (コンソール、映像の層) が元に戻るかを確認する。

