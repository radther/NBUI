#!/bin/sh
# Push the freshly built Neo UI release to a connected TrimUI Brick and reboot.
# Safe to leave running: it waits for ADB, verifies the card, and refuses to
# touch anything without /mnt/SDCARD/.system/tg5040.
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
ZIP=${1:-$ROOT/build/BASE/MinUI.zip}
EXPECTED=$(unzip -p "$ZIP" .system/version.txt | tr -d '\r' | head -1)

echo "[neo-install] waiting for ADB device..."
adb wait-for-device
adb shell 'test -d /mnt/SDCARD/.system/tg5040' >/dev/null 2>&1 || {
	echo "[neo-install] not a NextUI tg5040 card; aborting" >&2
	exit 1
}

current=$(adb shell 'cat /mnt/SDCARD/.system/version.txt 2>/dev/null' | tr -d '\r' | head -1)
echo "[neo-install] current version: $current"
if [ "$current" = "$EXPECTED" ]; then
	echo "[neo-install] already installed"
	exit 0
fi

# Keep a final data snapshot next to the earlier backups.
BK=/Users/toomosin/Developer/NextUI-backups/20261130-neo-ui-v2
mkdir -p "$BK"
adb shell 'cd /mnt/SDCARD && find Roms Saves -type f | sort' > "$BK/files-before.txt"
adb shell 'cd /mnt/SDCARD && find Saves -type f -exec sha256sum {} + 2>/dev/null' > "$BK/saves-before.sha256"
adb pull /mnt/SDCARD/.userdata/shared/minuisettings.txt "$BK/minuisettings.txt" 2>/dev/null || true

local_sha=$(shasum -a 256 "$ZIP" | awk '{print $1}')
echo "[neo-install] pushing $ZIP ($local_sha)"
adb push "$ZIP" /mnt/SDCARD/MinUI.zip >/dev/null
device_sha=$(adb shell 'sha256sum /mnt/SDCARD/MinUI.zip' | awk '{print $1}' | tr -d '\r')
[ "$local_sha" = "$device_sha" ] || {
	echo "[neo-install] hash mismatch: $local_sha vs $device_sha" >&2
	adb shell 'rm -f /mnt/SDCARD/MinUI.zip' || true
	exit 1
}
adb shell 'sync'
echo "[neo-install] rebooting into the updater"
adb shell reboot || true

# Wait for the new version to come back.
n=0
while [ $n -lt 180 ]; do
	sleep 2
	n=$((n + 1))
	v=$(adb shell 'cat /mnt/SDCARD/.system/version.txt 2>/dev/null' | tr -d '\r' | head -1 || true)
	if [ "$v" = "$EXPECTED" ]; then
		echo "[neo-install] updated to $v"
		break
	fi
done
if [ "$v" != "$EXPECTED" ]; then
	echo "[neo-install] update did not report $EXPECTED (last: $v)" >&2
	exit 1
fi

# Verify data stayed put.
adb shell 'cd /mnt/SDCARD && find Roms Saves -type f | sort' > "$BK/files-after.txt"
adb shell 'cd /mnt/SDCARD && find Saves -type f -exec sha256sum {} + 2>/dev/null' > "$BK/saves-after.sha256"
if diff -q "$BK/files-before.txt" "$BK/files-after.txt" >/dev/null && diff -q "$BK/saves-before.sha256" "$BK/saves-after.sha256" >/dev/null; then
	echo "[neo-install] ROM and save inventories unchanged"
else
	echo "[neo-install] WARNING: ROM/save inventory changed; check $BK" >&2
fi
pid=$(adb shell 'pidof nextui.elf' | tr -d '\r')
echo "[neo-install] nextui pid: ${pid:-not running}"
echo "[neo-install] done"
