PROG = wsfb-player
SRCS = wsfb_player.c nn_scale.c hwdec.c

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

OBJS = wsfb_player.o nn_scale.o hwdec.o
EXTRA_DEFS =

# Raspberry Pi の GPU による H.264 ハードウェアデコード (任意)。
# pkgsrc の misc/raspberrypi-userland が入っていれば自動で有効になる。
# 使わないときは: make WITH_HWDEC=no
# ilclient のソースは userland のパッケージに付属するものを使う。
WITH_HWDEC ?= yes
ILCLIENT ?= ${PREFIX}/src/hello_pi/libs/ilclient

.if ${WITH_HWDEC} != "no" && exists(${PREFIX}/include/bcm_host.h) && exists(${ILCLIENT}/ilclient.c)
HWDEC = yes
OBJS += ilclient.o ilcore.o
EXTRA_DEFS = -DWSFB_HWDEC
HW_CFLAGS = -DSTANDALONE -D__STDC_CONSTANT_MACROS -D__STDC_LIMIT_MACROS \
 -DTARGET_POSIX -D_LINUX -D_REENTRANT -DHAVE_LIBOPENMAX=2 -DOMX \
 -DOMX_SKIP64BIT -DUSE_EXTERNAL_OMX -DHAVE_LIBBCM_HOST \
 -DUSE_EXTERNAL_LIBBCM_HOST -DUSE_VCHIQ_ARM -Wno-deprecated-declarations
HW_INCLUDES = -I${PREFIX}/include/interface/vcos/pthreads \
 -I${PREFIX}/include/interface/vmcs_host/linux -I${ILCLIENT}
LIBS += -lopenmaxil -lbcm_host -lvcos -lvchiq_arm
.endif

all: ${PROG}

${PROG}: ${OBJS}
	${CC} ${CFLAGS} ${LDFLAGS_OPT} ${OBJS} -o ${PROG} ${LIBS}

wsfb_player.o: wsfb_player.c hwdec.h nn_scale.h
	${CC} ${CFLAGS} ${INCLUDES} -c wsfb_player.c

nn_scale.o: nn_scale.c nn_scale.h
	${CC} ${CFLAGS} ${INCLUDES} -c nn_scale.c

hwdec.o: hwdec.c hwdec.h
	${CC} ${CFLAGS} ${INCLUDES} ${EXTRA_DEFS} ${HW_CFLAGS} ${HW_INCLUDES} -c hwdec.c

.if defined(HWDEC)
ilclient.o: ${ILCLIENT}/ilclient.c
	${CC} ${CFLAGS} -fPIC ${INCLUDES} ${HW_CFLAGS} ${HW_INCLUDES} -c ${ILCLIENT}/ilclient.c

ilcore.o: ${ILCLIENT}/ilcore.c
	${CC} ${CFLAGS} -fPIC ${INCLUDES} ${HW_CFLAGS} ${HW_INCLUDES} -c ${ILCLIENT}/ilcore.c
.endif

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

