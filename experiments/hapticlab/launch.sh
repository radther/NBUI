#!/bin/sh
cd "$(dirname "$0")" || exit 1
exec ./hapticlab.elf > ./hapticlab.log 2>&1
