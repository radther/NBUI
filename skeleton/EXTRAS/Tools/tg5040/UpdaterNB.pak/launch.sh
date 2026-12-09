#!/bin/sh

cd "$(dirname "$0")" || exit 1
./updaternb --updaternb > updaternb.log 2>&1
