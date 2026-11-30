#!/bin/sh
# Build the full tg5040 (TrimUI Brick) release inside a Linux ARM64 Lima VM.
# No Docker or Podman is used: the VM runs the official TrimUI toolchain
# installed by scripts/setup-tg5040-toolchain.sh.
#
# Run from macOS:
#   scripts/lima-build.sh
#
# Then package on the host with:
#   make special package
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
VM=${NEXTUI_LIMA_VM:-cartridge}

if ! command -v limactl >/dev/null 2>&1; then
	echo "limactl not found. Install it with: brew install lima" >&2
	exit 1
fi

if ! limactl list -q | grep -qx "$VM"; then
	echo "creating Lima VM '$VM' (first run downloads Ubuntu ARM64)..."
	limactl start --name="$VM" --tty=false --cpus=6 --memory=8 --disk=40 \
		--mount-only "$ROOT:w" template://ubuntu-24.04
else
	limactl shell "$VM" -- true >/dev/null 2>&1 || limactl start "$VM"
fi

if ! limactl shell "$VM" -- test -d "$ROOT"; then
	echo "error: VM '$VM' does not mount $ROOT" >&2
	echo "add the mount with: limactl stop '$VM' && limactl edit '$VM' --mount '$ROOT:w' -y && limactl start '$VM'" >&2
	exit 1
fi

limactl shell "$VM" -- bash -lc "cd '$ROOT' && ./scripts/build-tg5040-release.sh"
