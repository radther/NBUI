#!/bin/sh
# Fast visual iteration loop for the tg5040 UI inside the Lima VM.
# Usage: scripts/lima-ui.sh root|gba|quick|switcher
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
STATE=${1:-root}
VM=${NEXTUI_LIMA_VM:-cartridge}

limactl shell "$VM" -- bash -lc "cd '$ROOT' && ./scripts/ui-shot-vm.sh '$STATE'"
