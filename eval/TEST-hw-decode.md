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


### 9.1 結果 (2026-12-17〜18、`main` @ 37e95c9、見張りあり)

同じ動画 `DDR.mp4` (止まった動画) を 10 回再生: 毎回 330.12 秒で最後まで再生、`exit=0`、`stalled` なし。

その後、種類の違う動画のループ (`for i in *.mp4`、640x360 〜 1280x720、長さは 15 秒〜25 分) を
`mon.sh` 付きで継続:

| 項目 | 結果 |
|---|---|
| 再生を終えた回数 | 925 回 (この時点) |
| `stalled` | 6 行 (1 回の停止で 2 行出るので、停止は 3 回) |
| `teardown timeout` | 1 回 (`exit=3`) |
| 停止後の次の動画 | 正常に再生 (`exit=0`)。GPU はプロセスの終了で回復する |

停止 3 回の内訳:

| ログの行 | 動画 | メモ |
|---|---|---|
| 2145, 2147 | 羊文学のコメント映像 (640x360) と表示されたが不確実 | 見張りなしの旧版。標準出力がバッファされ、`Playing:` の行は 1 つ前の動画のことがある |
| 3303, 3305 | 最初に報告した停止 (`DDR.mp4`、1280x720) | 同上。見張りなしの旧版で、プロセスは止まったまま残った |
| 3905, 3907, 3912 | `1000.mp4` (1280x720) | **確実** (行バッファ後)。再生開始から約 49 秒 (1458 パケット) で止まり、見張りが働いた (`exit=3`) |

- `1000.mp4` の停止は、直前に 25 分の動画 (44401 パケット) を再生し終えた直後の、種類の違う動画のループの中で起きた。
- 同じ動画の繰り返し (`short10.mp4` 400 回、`/home/jun/1000.mp4` 28 回、`DDR.mp4` 10 回) では、
  停止は 1 回も出ていない。停止は、種類の違う動画のループの中でだけ見られている。
  種類の違う動画を続けることが条件なのかどうかは、まだ分からない
  (GPU 側のメモリの断片化などの可能性。`mon.sh` の記録で確かめる)。
- 停止の位置、動画、解像度は毎回違う。動画のデータが原因とは考えにくい。

電源と温度: `vcgencmd get_throttled` = `0x0` (起動後、電圧低下も周波数の制限もなし)、
`measure_temp` = 39.0 〜 40.1 ℃。電源と熱は原因ではない。

### 9.2 ライブラリの静的解析 (2026-12-17)

`raspberrypi-userland` (pkgsrc と同じコミット 734d76b) の 359 ファイルと `wsfb-player` を調べた。

- `gcc -Wshadow`: ファイル全体の変数を関数内の変数が隠すのは `vchiq_lib.c:1429`
  (`vchiq_lib_mutex`、すでに直したバグ) の 1 件だけ。
- `cppcheck` (2.19、vchiq_arm、vcos、vmcs_host、openmaxil、bcm_host): メモリやファイルの
  リークの指摘は 0 件。指摘は、符号付き 31 ビットシフトの未定義動作、`printf` の書式の不一致、
  テスト用コード、`tvservice` のデバッグ出力の配列外参照など、動作に影響しにくいもの。
- `ilclient` のイベントは固定の 100 個の領域で、同じ内容のイベントは捨てられる。使い切っても、
  領域は増えない (リークではない)。
- `wsfb-player` (`hwdec.c`、`wsfb_player.c`、`nn_scale.c`): 指摘なし。ただし `hwdec.c` は
  OpenMAX のヘッダが無いため、疑似のヘッダでの解析で、範囲は限られる。
- 静的解析では、使い続けることで溜まる型の問題 (GPU 側の領域など) は見えない。

### 9.3 連続再生の監視 (`mon.sh`)

再生の前後に、GPU の空き領域、電源、温度、プロセスの状態を `/home/jun/mon.log` に記録する。
`vcgencmd` は `/dev/vchiq` を使うので、root (`sudo`) で実行する (一般ユーザーだと
`VCHI initialization failed`)。

```sh
#!/bin/sh
# usage: mon.sh LABEL   -- append GPU, power and process state to /home/jun/mon.log
{
echo "== $(date '+%F %T') $1"
for k in reloc_total reloc malloc_total malloc; do
	echo "gpu $k: $(sudo vcgencmd get_mem $k)"
done
echo "throttled: $(sudo vcgencmd get_throttled)  temp: $(sudo vcgencmd measure_temp)"
for p in $(pgrep wsfb-player); do
	echo "pid $p: $(ps -o rss= -o vsz= -o nlwp= -p $p)  fds: $(fstat -p $p | wc -l)"
done
} >> /home/jun/mon.log 2>&1
```

基準値 (RPi 3、1280x720 の再生中): `reloc` 218M / 236M、`malloc` 10M / 12M、rss 約 17 MB、
スレッド 7 本、`fds` 39。再生を重ねても、これらが動かないかを見る。

ループは、`mon.sh "before $i"` → `wsfb-player` → `echo "exit=$? $i"` → `mon.sh "after $i"`。
`exit=3` は見張りが働いたことを示す。

未確定: 止まった時の GPU の値 (次の停止の記録を待つ)。

## 10. Raspberry Pi 2 Model B Rev 1.2 (earmv6hf、2026-12-18)

`rpi21`: NetBSD 11.99.5、`RPI2` カーネル、`uname -p` = `earmv6hf`、Cortex-A53 600 MHz、
ファームウェア 2024-12-05、`raspberrypi-userland-20170109nb3` (パッチ入りの tree から作ったので **パッチあり**。
`PKGREVISION` を上げる前に作ったため、名前は nb3。試験のあとに nb4 に入れ替えた。
今の nb4 の `BUILD_DATE` は 2026-12-15 18:14)、`ffmpeg7-7.1.5nb5`。
画面は 1280x720。`mlterm-wscons` と `sayaka` が動いたまま。

| 経路 | コマンド | 結果 |
|---|---|---|
| ソフトウェア | `WSFB_HWDEC=1 sudo wsfb-player 1000.mp4` | `sudo` が環境変数を消すので、実際はソフトウェア。21.73 FPS、3164 フレーム中 871 を破棄、105.5 秒で Ctrl-C |
| ハードウェア | `sudo env WSFB_HWDEC=1 wsfb-player 1000.mp4` | 7276 パケット、242.49 秒、最後まで再生 |

- 1280x720 を等倍で表示するだけでも、NEON のない earmv6hf では実時間に追いつかない。
  ハードウェアデコードの効果が大きい。
- `WSFB_HWDEC=1 sudo ...` ではハードウェア経路にならない (README に注意を書いた)。
- 未確認: 100 回の安定性の試験、画面の見た目
  (なめらかさ、終了後のコンソール)。

## 11. 停止 (2): OMX_EmptyThisBuffer が返らない (earmv7hf、2026-12-18)

`armv73` (earmv7hf のテスト機)。見張りの入った版 (`strings` で `teardown timeout` を確認) で、
`for i in *.mp4` の連続再生中に止まった。動画は 1920x1080、60 fps、12 Mbps、H.264 High、
3 分 18 秒。再生開始 (6:18) から 13 分以上、`Il` のまま。CPU 時間は 8 秒。

- ログの末尾は `Playing: ... (hardware decoder, 1920x1080)` だけ。`stalled` も
  `teardown timeout` も出ていない (見張りが働かなかった)。
- gdb: メインスレッドは `hwdec_play` → `ilcs_pass_buffer` (libopenmaxil) → `_ksem_wait`。
  つまり `OMX_EmptyThisBuffer()` が GPU の返事を待って戻らない。ほかのスレッドは
  vchiq と OpenMAX の通常の待ち。
- 入力バッファが 5 秒返らない見張り (`get_buffer()`) と、終了処理の 20 秒の見張りは、
  この呼び出しの中では働かない (穴だった)。
- 1080p60 は VideoCore IV のデコーダの公式の範囲 (1080p30) を超える、という仮説を
  立てたが、11.1 で否定された (原因は userland のバグ)。

対策: 見張り (`alarm`) を再生の全体に広げた。準備に 30 秒、パケットの間に 20 秒、
終了処理に 20 秒。時間切れで、`setup timeout`、`playback timeout`、`teardown timeout`
のどれかを出して、ステータス 3 で終了する。

確認手順:
1. 同じ動画 (1080p60) を、`sudo env WSFB_HWDEC=1 wsfb-player FILE` で再生する。止まるか、
   止まるなら再生開始から何秒か。止まった時に `playback timeout` で終了するか。
2. 3 回繰り返して、同じ位置で止まるか (動画のデータ、または負荷) を見る。
3. 1080p30 の動画で同じことをして、60 fps だけの問題かを見る。

### 11.1 結果: パッチなしと、パッチありの比較 (armv73、2026-12-18)

同じ動画 (`小倉唯 Q.E.D..mp4`、1920x1080、60 fps、12 Mbps、3 分 18 秒) を、同じ機器
(`armv73`) で、`raspberrypi-userland` だけを入れ替えて再生した。

| userland | 1 回目 | 2 回目 | 3 回目 |
|---|---|---|---|
| 20170109nb3 (パッチなし) | segfault | playback timeout | segfault |
| 20170109nb4 (vchiq の mutex パッチ、Release `-O2`) | 完走 | 完走 | 完走 |

nb4 の 3 回は、どれも 11903 パケットを送り、経過時間は 218.82、218.62、218.60 秒だった。
見張り (progress watchdog) の誤作動は、218 秒の再生でも出なかった。
`pkg_info -E raspberrypi-userland` で、`raspberrypi-userland-20170109nb4` を確認した。

結論:
- 1080p60 での segfault と停止は、デコーダの性能の限界ではなく、`vchiq_lib.c` の mutex の
  バグ (7 節、PR pkg/61202) が原因だった。パッチで解消する。
- `hwdec_supported()` に fps の制限を入れる必要はない。
- 11 節の 1 回目の停止 (`OMX_EmptyThisBuffer` が返らない) も、同じ原因の可能性が高い。

### 11.2 armv72 の連続試験の userland について

9 節の連続試験 (925 回、stall 3 回、teardown timeout 1 回) に使った `armv72` の
`raspberrypi-userland-20170109nb3` は、2026-12-16 10:35 のビルドで、vchiq のパッチは
入っていた。ただし、`libopenmaxil.so` に `ILCS: unexpected response for xid %d` が
入っており、デバッグ用の `vcilcs.c` のパッチ (`vcos_assert(0)` を警告に置き換える)
も入ったビルドだった。`omxplayer.log` (stderr も記録) に `unexpected response` は 0 件。
この稀な stall は、mutex のバグとは別の原因である。

2026-12-18 に、`armv72` を Release の nb4 (vchiq と RaspiVidYUV のパッチだけ) に入れ替え、
連続試験をやり直した。旧ログは `omxplayer-nb3dbg.log`、`mon-nb3dbg.log` に保存した。
nb4 での結果は、試験が進んだら追記する。
