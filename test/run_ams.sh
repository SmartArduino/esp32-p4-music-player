#!/bin/bash
# Host tests for the iPhone remote (main/ams_core.c). Needs GCC (WSL or Linux).
set -euo pipefail
cd "$(dirname "$0")/.."
exe=$(mktemp "${TMPDIR:-/tmp}/music-ams.XXXXXXXX")
trap 'rm -f -- "$exe"' EXIT
gcc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -g -O1 -fsanitize=address,undefined \
    -Imain test/test_ams.c main/{ams_core,text,gbk_table}.c -o "$exe"
"$exe"
