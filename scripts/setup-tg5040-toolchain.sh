#!/bin/sh
# Install the official TrimUI aarch64 cross toolchain on a Linux ARM64 host.
# No container runtime is required. Intended for a Lima VM or GitHub's arm64
# runners.
set -eu

if [ "$(uname -s)" != "Linux" ] || [ "$(uname -m)" != "aarch64" ]; then
	echo "error: this script needs a Linux ARM64 host (use scripts/lima-build.sh on macOS)" >&2
	exit 1
fi

ROOT=$(cd "$(dirname "$0")/.." && pwd)
PREFIX=${TG5040_PREFIX:-/opt/tg5040}
TOOLCHAIN="$PREFIX/toolchain"
TRIPLE=aarch64-nextui-linux-gnu
GCC="$TOOLCHAIN/bin/$TRIPLE-gcc"
SYSROOT="$TOOLCHAIN/$TRIPLE/libc"

for cmd in make gcc pkg-config wget xz zip cmake ninja autoconf automake libtool autopoint gettext; do
	if ! command -v "$cmd" >/dev/null 2>&1; then
		echo "installing build dependencies..."
		sudo apt-get update -qq
		sudo apt-get install -y -qq \
			build-essential pkg-config wget xz-utils zip unzip git \
			cmake ninja-build autotools-dev autoconf automake autopoint \
			libtool po4a m4 gettext python3 ca-certificates libncurses-dev
		break
	fi
done

if [ ! -x "$GCC" ] || [ ! -f "$SYSROOT/usr/include/SDL2/SDL.h" ]; then
	TC_URL="https://github.com/LoveRetro/gcc-arm-8.3-aarch64-tg5040/releases/download/v8.3.0-20260204-190602-d37268f5/gcc-8.3.0-aarch64-nextui-linux-gnu-arm64-host.tar.xz"
	SDK_URL="https://github.com/trimui/toolchain_sdk_smartpro/releases/download/20231018/SDK_usr_tg5040_a133p.tgz"

	sudo mkdir -p "$TOOLCHAIN"
	sudo chown -R "$(id -u):$(id -g)" "$PREFIX"
	TMP=$(mktemp -d)
	trap 'rm -rf "$TMP"' EXIT

	echo "downloading toolchain..."
	wget -q -O "$TMP/toolchain.tar.xz" "$TC_URL"
	tar -xJf "$TMP/toolchain.tar.xz" -C "$TOOLCHAIN" --strip-components=2

	echo "downloading tg5040 sysroot/SDK..."
	wget -q -O "$TMP/sdk.tgz" "$SDK_URL"
	# the sysroot archive contains read-only modes; extract as root then hand back
	sudo mkdir -p "$SYSROOT"
	sudo tar -xzf "$TMP/sdk.tgz" -C "$SYSROOT"
	sudo chown -R "$(id -u):$(id -g)" "$PREFIX"
fi

# CMake toolchain file used by libchdr, mGBA and the support libraries.
cp "$ROOT/scripts/tg5040-toolchain.cmake" "$TOOLCHAIN/Toolchain.cmake"

# The SDK tarball contains read-only directory modes (eg. usr/libexec). Make the
# sysroot writable for the current user so support libraries can install.
chmod -R u+w "$SYSROOT"

# Local install prefix for rcheevos, libchdr and libmsettings.
mkdir -p "${TG5040_LOCAL_PREFIX:-/opt/tg5040/nextui}/include" \
	"${TG5040_LOCAL_PREFIX:-/opt/tg5040/nextui}/lib"

"$GCC" --version | head -1
echo "toolchain ready: $TOOLCHAIN"
