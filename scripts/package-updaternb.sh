#!/bin/sh
# Package the UpdaterNB tool pak from the Settings binaries.
#
# The updater reuses the Settings app shell and Neo menu drawing, so the
# standalone pak is a copy of settings.elf started with --updaternb. The pak
# ships its own binary so it keeps working after switching the firmware back to
# upstream NextUI.
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"

PLATFORMS=${PLATFORMS:-"tg5040 tg5050 h700"}
PAK_NAME=UpdaterNB
DEST_DIR="build/BASE"
WORK_DIR=$(mktemp -d "${TMPDIR:-/tmp}/updaternb-pak.XXXXXX")
trap 'rm -rf "$WORK_DIR"' EXIT

mkdir -p "$DEST_DIR"

for platform in $PLATFORMS; do
    binary="workspace/all/settings/build/$platform/settings.elf"
    if [ ! -f "$binary" ]; then
        echo "missing $binary; build Settings for $platform first" >&2
        exit 1
    fi

    pak_dir="$WORK_DIR/Tools/$platform/$PAK_NAME.pak"
    mkdir -p "$pak_dir"
    cp "$binary" "$pak_dir/updaternb"
    cp "workspace/all/updaternb/pak.json" "$pak_dir/pak.json"
    cat > "$pak_dir/launch.sh" <<'LAUNCH'
#!/bin/sh

cd "$(dirname "$0")" || exit 1
./updaternb --updaternb > updaternb.log 2>&1
LAUNCH
    chmod +x "$pak_dir/launch.sh"
done

(cd "$WORK_DIR" && rm -f "$ROOT/$DEST_DIR/$PAK_NAME.pakz" && zip -qr "$ROOT/$DEST_DIR/$PAK_NAME.pakz" Tools)
echo "$ROOT/$DEST_DIR/$PAK_NAME.pakz"
