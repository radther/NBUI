#!/bin/sh
# Runs on Linux ARM64 inside the Lima VM. Builds the desktop UI, launches it
# under Xvfb, navigates to a screen and writes a screenshot.
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
STATE=${1:-root}
OUT=/tmp/neo-ui-$STATE.png
DISPLAY_NUM=$((120 + ($$ % 20)))

export CROSS_COMPILE=/usr/bin/
export PREFIX=/usr
export PREFIX_LOCAL=/var/tmp/nextui
export UNAME_S=Linux
export PLATFORM=desktop
export UNION_PLATFORM=desktop
export DEVICE=brick

cd "$ROOT/workspace/all/nextui"
make PLATFORM=desktop >/tmp/neo-ui-build.log 2>&1

DISPLAY=:$DISPLAY_NUM Xvfb :$DISPLAY_NUM -screen 0 1024x768x24 -ac +extension GLX +render -noreset >/tmp/neo-ui-xvfb.log 2>&1 &
XVFB=$!
trap 'kill $APP 2>/dev/null || true; kill $XVFB 2>/dev/null || true' EXIT
sleep 0.7

rm -f /tmp/last.txt
DISPLAY=:$DISPLAY_NUM LD_LIBRARY_PATH=/var/tmp/nextui/lib ./build/desktop/nextui.elf >/tmp/neo-ui-app.log 2>&1 &
APP=$!
sleep 2.5

WID=$(DISPLAY=:$DISPLAY_NUM xdotool search --onlyvisible --class nextui | head -1)
if [ -z "$WID" ]; then
	echo "nextui window did not appear" >&2
	tail -40 /tmp/neo-ui-app.log >&2
	exit 1
fi
DISPLAY=:$DISPLAY_NUM xdotool windowactivate --sync "$WID" 2>/dev/null || DISPLAY=:$DISPLAY_NUM xdotool windowfocus "$WID"

case "$STATE" in
	root) ;;
	gba)
		DISPLAY=:$DISPLAY_NUM xdotool key --delay 100 --clearmodifiers --window "$WID" Down
		sleep 0.7
		DISPLAY=:$DISPLAY_NUM xdotool key --delay 100 --clearmodifiers --window "$WID" Down
		sleep 0.9
		DISPLAY=:$DISPLAY_NUM xdotool key --delay 100 --clearmodifiers --window "$WID" s
		;;
	quick)
		DISPLAY=:$DISPLAY_NUM xdotool key --clearmodifiers --window "$WID" space
		;;
	switcher)
		DISPLAY=:$DISPLAY_NUM xdotool key --clearmodifiers --window "$WID" grave
		;;
	*) echo "unknown state: $STATE" >&2; exit 2 ;;
esac

sleep 0.8
DISPLAY=:$DISPLAY_NUM import -window root "$OUT"
echo "$OUT"
