#! /bin/bash

set -euo pipefail

# BlueZ 5.78, SBC 2.1 and bluez-alsa 4.1.0.
# 5.80 needs a newer ncurses, 5.79 has obexd warnings, 5.78 is the version
# that matches the TrimUI userspace. Cross pkg-config must point at the SDK
# sysroot (see scripts/setup-tg5040-libs.sh).
rm -rf /tmp/bluez /tmp/sbc /tmp/bluez-alsa
trap 'rm -rf /tmp/bluez /tmp/sbc /tmp/bluez-alsa' EXIT

echo "building bluez 5.78..."
git clone --depth 1 --branch 5.78 https://github.com/bluez/bluez.git /tmp/bluez
cd /tmp/bluez
sed -i 's/-lreadline\b/-lreadline -L\/usr\/lib -lncurses/g' Makefile.tools
./bootstrap
./configure \
	--host=$CROSS_TRIPLE \
	--prefix=/usr \
	--sysconfdir=/etc \
	--localstatedir=/var \
	--enable-library \
	--disable-systemd \
	--disable-udev \
	--disable-cups \
	--disable-manpages \
	--with-sysroot=$SYSROOT
make -j"$(nproc)"
make install DESTDIR="$SYSROOT"

echo "building sbc 2.1..."
git clone --depth 1 --branch 2.1 https://git.kernel.org/pub/scm/bluetooth/sbc.git /tmp/sbc
cd /tmp/sbc
autoreconf --install
mkdir build
cd build
../configure \
	--host=$CROSS_TRIPLE \
	--prefix=/usr \
	--with-sysroot=$SYSROOT
make -j"$(nproc)"
make install DESTDIR="$SYSROOT"

echo "building bluez-alsa 4.1.0..."
git clone --depth 1 --branch v4.1.0 https://github.com/arkq/bluez-alsa.git /tmp/bluez-alsa
cd /tmp/bluez-alsa
autoreconf --install
mkdir build
cd build
# needs to match the TrimUI OS layout
# /usr/share/alsa/alsa.conf.d (matches alsa 1.16 and below)
../configure \
	--host=$CROSS_TRIPLE \
	--prefix=/usr \
	--with-sysroot=$SYSROOT \
	--with-alsaconfdir=/usr/share/alsa/alsa.conf.d \
	--with-alsaplugindir=/usr/lib/alsa-lib \
	--with-dbusconfdir=/etc/dbus-1/system.d
make -j"$(nproc)"
make install DESTDIR="$SYSROOT"
