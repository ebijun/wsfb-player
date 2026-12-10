#!/bin/sh
#
# Play a video with wsfb-player while another program that draws on the same
# screen (for example mlterm-wscons with sayaka) is stopped, then let that
# program continue.  Without this the other program keeps drawing into the
# framebuffer and breaks the video.
#
# Usage: play-suspend.sh VIDEO [PROCESS_NAME] [wsfb-player options...]
#   PROCESS_NAME  process to stop (default: mlterm-wscons)
#
# Environment:
#   WSFB_PLAYER   path of wsfb-player (default: found in PATH, then /usr/pkg/bin)
#   WSFB_LOG      file for the player's output (default: /dev/null)
#   SUDO          command used to run kill and the player (default: sudo;
#                 set SUDO= when running as root, e.g. from root's crontab)
#
# While the process is stopped it does not read the keyboard either, so Ctrl-C
# cannot stop the video from its own terminal: start this from cron, from
# another login (ssh) or let the video end.  The process is always continued
# when the script ends (also on INT / TERM / HUP), except after kill -9.
#
# cron has a minimal PATH: give WSFB_PLAYER, or the full path of this script.

if [ $# -lt 1 ]; then
	echo "usage: $0 VIDEO [PROCESS_NAME] [wsfb-player options...]" >&2
	exit 2
fi
VIDEO=$1
NAME=${2:-mlterm-wscons}
[ $# -ge 2 ] && shift 2 || shift
SUDO=${SUDO-sudo}
LOG=${WSFB_LOG:-/dev/null}
PLAYER=${WSFB_PLAYER:-$(command -v wsfb-player || echo /usr/pkg/bin/wsfb-player)}
PGREP=$(command -v pgrep || echo /usr/bin/pgrep)

PIDS=$($PGREP -x "$NAME")

cont() {
	[ -n "$PIDS" ] && $SUDO kill -CONT $PIDS
	PIDS=""
}
trap cont EXIT
trap 'cont; exit 1' INT TERM HUP

[ -n "$PIDS" ] && $SUDO kill -STOP $PIDS
# the player restores the screen before it exits; the process continues after that
$SUDO "$PLAYER" -f "$@" "$VIDEO" > "$LOG" 2>&1
