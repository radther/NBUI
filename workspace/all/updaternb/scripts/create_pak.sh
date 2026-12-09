#!/bin/bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

DIST_DIR="dist"
PAK_DIR_NAME="UpdaterNB"
BINARY="${UPDATER_BINARY:-}"
if [ -z "$BINARY" ]; then
    for candidate in target/aarch64-unknown-linux-gnu/release/nbui-updater target/release/nbui-updater; do
        if [ -f "$candidate" ]; then
            BINARY="$candidate"
            break
        fi
    done
fi
ZIP_FILE="UpdaterNB.pakz"

if [ -z "$BINARY" ] || [ ! -f "$BINARY" ]; then
    echo "missing updater binary" >&2
    echo "build with: cargo build --release" >&2
    exit 1
fi

rm -rf "$DIST_DIR"
for PLATFORM in tg5040 tg5050 h700; do
    PAK_DIR="${DIST_DIR}/Tools/${PLATFORM}/${PAK_DIR_NAME}.pak"
    mkdir -p "$PAK_DIR"
    cp "$BINARY" "${PAK_DIR}/updaternb"
    cp "pak.json" "${PAK_DIR}/pak.json"
    cat > "${PAK_DIR}/launch.sh" <<'LAUNCH'
#!/bin/sh
cd "$(dirname "$0")"
:> logs.txt
while : ; do
    ./updaternb 2>&1 >> logs.txt
    [ $? -eq 5 ] || break
done
LAUNCH
    chmod +x "${PAK_DIR}/launch.sh"
done

(cd "$DIST_DIR" && rm -f "../${ZIP_FILE}" && zip -qr "../${ZIP_FILE}" Tools)
echo "$ROOT/${ZIP_FILE}"
