#!/bin/bash
# Records short desktop-simulator clips for the Neo UI marketing page.
# Runs inside the Lima VM (Ubuntu ARM64). Usage:
#   scripts/record-ui-clips-vm.sh [clip|all]
# The `scraper` clip expects working credentials in the fixture and an empty
# Game Boy Color `.media` cache; restore both after recording.
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
SIM=/Users/toomosin/Developer/NextUI/.ui-sd
OUT_DIR=${OUT_DIR:-$ROOT/screenshots/neo/clips}
DISPLAY_NUM=${DISPLAY_NUM:-$((150 + ($$ % 40)))}
D=":$DISPLAY_NUM"
CLIP=${1:-all}

mkdir -p "$OUT_DIR" /tmp/neo-clips
STATE_BACKUP=/tmp/neo-clips/state-backup
mkdir -p "$STATE_BACKUP"

backup_state() {
	cp -p "$SIM/.userdata/shared/minuisettings.txt" "$STATE_BACKUP/" 2>/dev/null || true
	cp -p "$SIM/.userdata/shared/screenscraper.txt" "$STATE_BACKUP/" 2>/dev/null || true
	cp -p "$SIM/.userdata/shared/ledsettings.txt" "$STATE_BACKUP/" 2>/dev/null || true
	cp -p "$SIM/.userdata/shared/ledsettings_brick.txt" "$STATE_BACKUP/" 2>/dev/null || true
	cp -p "$SIM/.userdata/desktop/msettings.bin" "$STATE_BACKUP/" 2>/dev/null || true
	cp -p "$SIM/.userdata/shared/.minui/recent.txt" "$STATE_BACKUP/" 2>/dev/null || true
}

restore_state() {
	[ -f "$STATE_BACKUP/minuisettings.txt" ] && cp -p "$STATE_BACKUP/minuisettings.txt" "$SIM/.userdata/shared/" || true
	[ -f "$STATE_BACKUP/screenscraper.txt" ] && cp -p "$STATE_BACKUP/screenscraper.txt" "$SIM/.userdata/shared/" || true
	[ -f "$STATE_BACKUP/ledsettings.txt" ] && cp -p "$STATE_BACKUP/ledsettings.txt" "$SIM/.userdata/shared/" || true
	[ -f "$STATE_BACKUP/ledsettings_brick.txt" ] && cp -p "$STATE_BACKUP/ledsettings_brick.txt" "$SIM/.userdata/shared/" || true
	[ -f "$STATE_BACKUP/msettings.bin" ] && cp -p "$STATE_BACKUP/msettings.bin" "$SIM/.userdata/desktop/" || true
	[ -f "$STATE_BACKUP/recent.txt" ] && cp -p "$STATE_BACKUP/recent.txt" "$SIM/.userdata/shared/.minui/" || true
}

FF_PID=""
XVFB=""
LAUNCHER=""
WID=""

cleanup_clip() {
	if [ -n "$FF_PID" ]; then
		kill -INT "$FF_PID" 2>/dev/null || true
		wait "$FF_PID" 2>/dev/null || true
		FF_PID=""
	fi
	rm -f /tmp/nextui_exec /tmp/next /tmp/nextui_return_view /tmp/nextui_return.raw /tmp/nextui_launch.raw
	if [ -n "$LAUNCHER" ]; then
		kill -TERM -- "-$LAUNCHER" 2>/dev/null || true
		sleep 0.1
		kill -KILL -- "-$LAUNCHER" 2>/dev/null || true
		wait "$LAUNCHER" 2>/dev/null || true
		LAUNCHER=""
	fi
	pkill -f "$SIM/.system/desktop/bin/nextui.elf" 2>/dev/null || true
	pkill -f "$ROOT/workspace/all" 2>/dev/null || true
	pkill -f "$SIM/Tools/desktop" 2>/dev/null || true
	if [ -n "$XVFB" ]; then
		kill "$XVFB" 2>/dev/null || true
		wait "$XVFB" 2>/dev/null || true
		XVFB=""
	fi
	WID=""
}

cleanup_all() {
	cleanup_clip
	restore_state
}
trap cleanup_all EXIT

find_nextui() {
	for i in $(seq 1 80); do
		WID=$(DISPLAY="$D" xdotool search --onlyvisible --class nextui 2>/dev/null | head -1 || true)
		[ -n "$WID" ] && return 0
		sleep 0.1
	done
	return 1
}

wait_nextui() {
	if ! find_nextui; then
		echo "nextui window did not appear" >&2
		tail -30 /tmp/neo-clips-app.log >&2 || true
		exit 1
	fi
	DISPLAY="$D" xdotool windowfocus "$WID" 2>/dev/null || true
}

wait_nextui_return() {
	if ! find_nextui; then
		echo "nextui window did not reappear" >&2
		exit 1
	fi
	DISPLAY="$D" xdotool windowfocus "$WID" 2>/dev/null || true
	sleep 0.9
}

refresh_wid() {
	WID=$(DISPLAY="$D" xdotool search --onlyvisible --name ".*" 2>/dev/null | awk '$1 > 1000 { print; exit }' || true)
	if [ -n "$WID" ]; then
		DISPLAY="$D" xdotool windowfocus "$WID" 2>/dev/null || true
	fi
}

wait_tool_window() {
	sleep 1.35
	refresh_wid
}

prepare_display() {
	cleanup_clip
	rm -f /tmp/next /tmp/nextui_return_view /tmp/nextui_return.raw /tmp/nextui_launch.raw \
		/tmp/last.txt /tmp/poweroff /tmp/reboot /tmp/nextui_exec
	Xvfb "$D" -screen 0 1024x768x24 -ac +extension GLX +render -noreset >/tmp/neo-clips-xvfb.log 2>&1 &
	XVFB=$!
	sleep 0.5
	setsid env DISPLAY="$D" "$SIM/.system/desktop/paks/MinUI.pak/launch.sh" >/tmp/neo-clips-app.log 2>&1 &
	LAUNCHER=$!
	wait_nextui
	sleep 2.0
}

key() {
	k=$1
	d=${2:-0.22}
	DISPLAY="$D" xdotool keydown --window "$WID" "$k" 2>/dev/null || true
	sleep 0.06
	DISPLAY="$D" xdotool keyup --window "$WID" "$k" 2>/dev/null || true
	sleep "$d"
}

key_hold() {
	k=$1
	hold=$2
	d=${3:-0.16}
	DISPLAY="$D" xdotool keydown --window "$WID" "$k" 2>/dev/null || true
	sleep "$hold"
	DISPLAY="$D" xdotool keyup --window "$WID" "$k" 2>/dev/null || true
	sleep "$d"
}

exit_chord() {
	DISPLAY="$D" xdotool keydown --window "$WID" grave 2>/dev/null || true
	DISPLAY="$D" xdotool keydown --window "$WID" Return 2>/dev/null || true
	sleep 0.14
	DISPLAY="$D" xdotool keyup --window "$WID" Return 2>/dev/null || true
	DISPLAY="$D" xdotool keyup --window "$WID" grave 2>/dev/null || true
	sleep 0.25
}

start_capture() {
	name=$1
	OUT="$OUT_DIR/$name.mp4"
	ffmpeg -hide_banner -loglevel error -nostdin -y \
		-f x11grab -draw_mouse 0 -framerate 30 -video_size 1024x768 -i "$D+0,0" \
		-c:v libx264 -preset veryfast -crf 16 -pix_fmt yuv420p -movflags +faststart -r 30 \
		"$OUT" &
	FF_PID=$!
	sleep 0.75
}

stop_capture() {
	sleep ${TAIL_SLEEP:-0.9}
	kill -INT "$FF_PID" 2>/dev/null || true
	wait "$FF_PID" 2>/dev/null || true
	FF_PID=""
	echo "$OUT"
}

####################
# Pre-navigation

prep_tools_list() {
	key space 0.55
	key Right 0.16
	key Right 0.16
	key Right 0.16
	key s 0.85
}

prep_gba_list() {
	key Down 0.16
	key Down 0.16
	key s 0.85
}

prep_scraper_tool() {
	prep_tools_list
	# Tools list is alphabetical: Scraper is second from the bottom.
	key Up 0.18
	key Up 0.18
	key s 0.30
	wait_tool_window
}

####################
# Clips

clip_home_scroll() {
	prepare_display
	start_capture home-scroll
	for i in 1 2 3 4 5 6 7; do key Down 0.30; done
	for i in 1 2 3 4 5 6 7; do key Up 0.28; done
	stop_capture
}

clip_gba_scroll() {
	prepare_display
	prep_gba_list
	start_capture gba-scroll
	key Down 0.38
	key Down 0.38
	key Down 0.38
	key Down 0.38
	key Down 0.38
	key Down 0.38
	key Down 0.38
	key Down 0.38
	key Down 0.38
	key Down 0.38
	key Up 0.32
	key Up 0.32
	stop_capture
}

clip_quick_menu() {
	prepare_display
	start_capture quick-menu
	key space 0.85
	key Right 0.45
	key Right 0.45
	key Right 0.45
	key Down 0.45
	key Right 0.34
	key Right 0.34
	key Right 0.34
	key Right 0.34
	key Up 0.45
	key a 0.8
	stop_capture
}

clip_collections() {
	prepare_display
	start_capture collections
	key space 0.70
	key Right 0.36
	key s 0.80
	key Down 0.32
	key s 0.80
	key Down 0.36
	key Down 0.36
	key Down 0.36
	key Down 0.36
	key Up 0.34
	key a 0.65
	key a 0.65
	stop_capture
}

clip_tools_list() {
	prepare_display
	start_capture tools-list
	key space 0.60
	key Right 0.20
	key Right 0.20
	key Right 0.20
	key s 0.75
	for i in 1 2 3 4 5 6 7 8 9; do key Down 0.28; done
	stop_capture
}

clip_settings_tool() {
	prepare_display
	prep_tools_list
	key Up 0.32
	start_capture settings-tool
	key s 0.30
	wait_tool_window
	key Down 0.36
	key Down 0.36
	key Up 0.34
	key a 0.35
	wait_nextui_return
	stop_capture
}

clip_input_tool() {
	prepare_display
	prep_tools_list
	# From Battery (index 0), Up wraps to Settings and walks back to Input (5).
	key Up 0.26
	key Up 0.26
	key Up 0.26
	key Up 0.26
	key Up 0.26
	start_capture input-tool
	key s 0.30
	wait_tool_window
	key_hold s 0.34 0.16
	key_hold w 0.34 0.16
	key_hold q 0.34 0.16
	key_hold Up 0.40 0.16
	key_hold Right 0.40 0.16
	key_hold a 0.30 0.12
	exit_chord
	wait_nextui_return
	stop_capture
}

clip_led_control() {
	prepare_display
	prep_tools_list
	# From Battery (index 0), Up wraps to Settings and walks back to LedControl (6).
	key Up 0.26
	key Up 0.26
	key Up 0.26
	key Up 0.26
	start_capture led-control
	key s 0.30
	wait_tool_window
	key Down 0.34
	key Down 0.34
	key Up 0.32
	key a 0.35
	wait_nextui_return
	stop_capture
}

clip_scraper() {
	prepare_display
	prep_scraper_tool
	start_capture scraper
	# target list: All systems, GBA, GBC... select GBC and scrape
	key Down 0.34
	key Down 0.34
	key s 0.12
	GBC="$SIM/Roms/Game Boy Color (GBC)"
	for i in $(seq 1 80); do
		count=$(find "$GBC/.media" -maxdepth 1 -name '*.json' 2>/dev/null | wc -l | tr -d ' ')
		[ "$count" -ge 3 ] && break
		sleep 0.1
	done
	sleep 0.55
	stop_capture
}

clip_recents() {
	prepare_display
	start_capture recents
	key s 0.80
	key Down 0.38
	key Down 0.38
	key Up 0.34
	key Down 0.38
	key Up 0.34
	key a 0.65
	stop_capture
}

clip_quick_actions() {
	prepare_display
	start_capture quick-actions
	key space 0.75
	key Down 0.40
	key Right 0.30
	key Right 0.30
	key s 0.55
	key s 0.55
	key Right 0.30
	key s 0.55
	key s 0.55
	key a 0.85
	stop_capture
}

clip_battery_tool() {
	prepare_display
	prep_tools_list
	start_capture battery-tool
	key s 0.30
	wait_tool_window
	sleep 0.55
	key Tab 0.30
	sleep 0.35
	key a 0.35
	wait_nextui_return
	stop_capture
}

clip_gametracker_tool() {
	prepare_display
	prep_tools_list
	key Down 0.24
	key Down 0.24
	key Down 0.24
	key Down 0.24
	start_capture gametracker-tool
	key s 0.30
	wait_tool_window
	sleep 0.5
	key Down 0.36
	key Down 0.36
	key Up 0.34
	key a 0.35
	wait_nextui_return
	stop_capture
}

clip_clock_tool() {
	prepare_display
	prep_tools_list
	key Down 0.24
	key Down 0.24
	start_capture clock-tool
	key s 0.30
	wait_tool_window
	sleep 0.55
	key Right 0.34
	key Down 0.34
	key Tab 0.34
	key a 0.35
	wait_nextui_return
	stop_capture
}

clip_files_tool() {
	prepare_display
	prep_tools_list
	key Down 0.24
	key Down 0.24
	key Down 0.24
	start_capture files-tool
	key s 0.30
	sleep 1.55
	refresh_wid
	sleep 0.55
	key Down 0.36
	key Down 0.36
	key Up 0.34
	# Menu opens the system overlay; CLOSE FILES is the third item.
	key space 0.50
	key Down 0.32
	key Down 0.32
	key s 0.35
	wait_nextui_return
	stop_capture
}

clip_pakstore_tool() {
	prepare_display
	prep_tools_list
	key Down 0.24
	key Down 0.24
	key Down 0.24
	key Down 0.24
	key Down 0.24
	key Down 0.24
	key Down 0.24
	start_capture pakstore-tool
	key s 0.30
	sleep 1.55
	refresh_wid
	sleep 0.55
	key s 0.45
	key Down 0.36
	key Down 0.36
	key Up 0.34
	key a 0.45
	sleep 0.35
	key a 0.45
	wait_nextui_return
	stop_capture
}

run_clip() {
	name=$1
	case "$name" in
		home-scroll) clip_home_scroll ;;
		gba-scroll) clip_gba_scroll ;;
		quick-menu) clip_quick_menu ;;
		collections) clip_collections ;;
		tools-list) clip_tools_list ;;
		settings-tool) clip_settings_tool ;;
		input-tool) clip_input_tool ;;
		led-control) clip_led_control ;;
		scraper) clip_scraper ;;
		recents) clip_recents ;;
		quick-actions) clip_quick_actions ;;
		battery-tool) clip_battery_tool ;;
		gametracker-tool) clip_gametracker_tool ;;
		clock-tool) clip_clock_tool ;;
		files-tool) clip_files_tool ;;
		pakstore-tool) clip_pakstore_tool ;;
		*)
			echo "unknown clip: $name" >&2
			exit 2
			;;
	esac
	cleanup_clip
}

backup_state
if [ "$CLIP" = "all" ]; then
	for name in home-scroll gba-scroll quick-menu collections tools-list settings-tool input-tool led-control scraper recents quick-actions battery-tool gametracker-tool clock-tool files-tool pakstore-tool; do
		run_clip "$name"
	done
else
	run_clip "$CLIP"
fi
