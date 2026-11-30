#!/bin/sh
# Install the extra libraries the tg5040 NextUI build links against.
# Runs natively on Linux ARM64 (Lima VM / CI), no container runtime required.
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
PREFIX=${TG5040_PREFIX:-/opt/tg5040}
CROSS_TRIPLE=aarch64-nextui-linux-gnu
CROSS_ROOT="$PREFIX/toolchain"
SYSROOT="$CROSS_ROOT/$CROSS_TRIPLE/libc"
LOCAL_PREFIX=${TG5040_LOCAL_PREFIX:-/opt/tg5040/nextui}
SUPPORT="$ROOT/scripts/tg5040-support"

"$ROOT/scripts/setup-tg5040-toolchain.sh"

export CROSS_TRIPLE CROSS_ROOT SYSROOT
export CC="$CROSS_ROOT/bin/$CROSS_TRIPLE-gcc"
export CXX="$CROSS_ROOT/bin/$CROSS_TRIPLE-g++"
export AR="$CROSS_ROOT/bin/$CROSS_TRIPLE-ar"
export LD="$CROSS_ROOT/bin/$CROSS_TRIPLE-ld"
export PREFIX="$SYSROOT/usr"
export PREFIX_LOCAL="$LOCAL_PREFIX"
export CMAKE_TOOLCHAIN_FILE="$CROSS_ROOT/Toolchain.cmake"
export PKG_CONFIG_SYSROOT_DIR="$SYSROOT"
export PKG_CONFIG_PATH="$SYSROOT/usr/lib/pkgconfig:$SYSROOT/usr/share/pkgconfig"
export PKG_CONFIG_LIBDIR="$SYSROOT/usr/lib/pkgconfig:$SYSROOT/usr/share/pkgconfig"
export ALSA_CFLAGS="-I$SYSROOT/usr/include"
export ALSA_LIBS="-L$SYSROOT/usr/lib -lasound"
export PATH="$CROSS_ROOT/bin:$PATH"

have() { [ -e "$SYSROOT/usr/lib/$1" ]; }
bluez_ready() {
	have libbluetooth.so.3.19.15 && \
	[ -e "$SYSROOT/usr/bin/bluealsa" ] && \
	[ -e "$SYSROOT/usr/lib/libsbc.so.1.3.1" ] && \
	[ -e "$SYSROOT/usr/lib/alsa-lib/libasound_module_ctl_bluealsa.so" ] && \
	[ -e "$SYSROOT/etc/dbus-1/system.d/bluealsa.conf" ]
}

if have libsamplerate.so && [ -e "$SYSROOT/usr/include/samplerate.h" ]; then
	echo "libsamplerate: already installed"
else
	echo "=== building libsamplerate ==="
	bash "$SUPPORT/build-libsamplerate.sh"
fi

if have libzip.so && have liblzma.so && have libzstd.so; then
	echo "libzip/lzma/zstd: already installed"
else
	echo "=== building libzip + lzma/zstd/bzip2 ==="
	bash "$SUPPORT/build-libzip.sh"
fi

if have liblz4.so && [ -e "$SYSROOT/usr/include/lz4.h" ]; then
	echo "liblz4: already installed"
else
	echo "=== building lz4 ==="
	bash "$SUPPORT/build-lz4.sh"
fi

if bluez_ready; then
	echo "bluez/bluez-alsa/sbc: already installed"
else
	echo "=== building bluez + bluez-alsa + sbc ==="
	bash "$SUPPORT/build-bluez.sh"
fi

echo "tg5040 support libraries ready in $SYSROOT/usr"
