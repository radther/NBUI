#!/bin/sh
# Build the full NextUI tg5040 release natively on Linux ARM64.
# Run inside the Lima VM via scripts/lima-build.sh on macOS.
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"

if [ "$(uname -s)" != "Linux" ] || [ "$(uname -m)" != "aarch64" ]; then
	echo "Run this on Linux ARM64 (use scripts/lima-build.sh from macOS)." >&2
	exit 1
fi

./scripts/setup-tg5040-toolchain.sh
./scripts/setup-tg5040-libs.sh

make setup
make tg5040 COMPILE_CORES=true TOOLCHAIN_FILE=makefile.native-cross

echo
echo "Build complete: $ROOT/build"
echo "Package on the host with: make special package"
