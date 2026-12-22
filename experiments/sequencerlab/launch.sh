#!/bin/sh
cd "$(dirname "$0")" || exit 1
exec ./sequencerlab.elf > ./sequencerlab.log 2>&1
