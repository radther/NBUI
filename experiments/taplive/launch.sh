#!/bin/sh
cd "$(dirname "$0")" || exit 1
exec ./taplive.elf > ./taplive.log 2>&1
