PROG = wsfb-player
SRCS = wsfb_player.c nn_scale.c

PREFIX ?= /usr/pkg
CFLAGS ?= -O2

# CPU アーキテクチャ判定。
# `uname -m` は MACHINE (aarch64 でも earmv7hf でも "evbarm") を返すため使えない。
# CPU アーキテクチャ (MACHINE_ARCH) は `uname -p` で得られる:
#   aarch64 / earmv7hf / earmv6hf / powerpc / amd64 ...
# 上書きも可能: make WSFB_ARCH=earmv7hf
WSFB_ARCH != uname -p

# NEON を持つ 32-bit ARMv7 (Raspberry Pi 2 など) のみ -mfpu=neon を追加する。
#  - aarch64 は標準で NEON を含み、-mfpu オプション自体が存在しない
#  - earmv6hf (Raspberry Pi 1 / Zero) の ARM1176 は NEON を持たない
.if ${WSFB_ARCH} == "earmv7hf" || ${WSFB_ARCH} == "earmv7hfeb"
CFLAGS += -mfpu=neon
.endif

INCLUDES = -I${PREFIX}/include/ffmpeg7 -I${PREFIX}/include
LDFLAGS_OPT = -L${PREFIX}/lib/ffmpeg7 -Wl,-R${PREFIX}/lib/ffmpeg7 \
 -L${PREFIX}/lib -Wl,-R${PREFIX}/lib -Wl,-rpath-link,${PREFIX}/lib

LIBS = -pthread -lavformat -lavcodec -lswscale -lavutil

all: ${PROG}

${PROG}: ${SRCS}
	${CC} ${CFLAGS} ${INCLUDES} ${LDFLAGS_OPT} ${SRCS} -o ${PROG} ${LIBS}

clean:
	rm -f ${PROG} *.o

# 発表スライド (Marp) を HTML に書き出す: make slides
# Node.js (npx) が必要。ビルドの既定ターゲットには含まれない。
#   make slides MARP="marp"      # marp-cli をインストール済みの場合 (slides-pptx も同じ)
MARP ?= npx @marp-team/marp-cli
SLIDES = docs/osc-slides

slides: ${SLIDES}.html

${SLIDES}.html: ${SLIDES}.md
	${MARP} ${SLIDES}.md --html -o ${SLIDES}.html

# PowerPoint 形式: make slides-pptx
# 各スライドが画像になる (PowerPoint 上では文字を編集できない)。
# 編集できる形にするには: make slides-pptx MARP_PPTX_OPT=--pptx-editable
# (実験的な機能で LibreOffice が必要。表やグラフの見た目が崩れることがある)
MARP_PPTX_OPT ?= --pptx

slides-pptx: ${SLIDES}.pptx

${SLIDES}.pptx: ${SLIDES}.md docs/speedup.svg
	${MARP} ${SLIDES}.md ${MARP_PPTX_OPT} --allow-local-files -o ${SLIDES}.pptx

clean-slides:
	rm -f ${SLIDES}.html ${SLIDES}.pptx

.PHONY: all clean slides slides-pptx clean-slides

