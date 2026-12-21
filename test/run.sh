#!/bin/bash
# Host tests. Needs GCC, CMake, Ninja, libpng-dev and Python 3 (WSL or Linux).
set -euo pipefail
cd "$(dirname "$0")/.."
exe=$(mktemp "${TMPDIR:-/tmp}/music-core.XXXXXXXX")
trap 'rm -f -- "$exe"' EXIT
gcc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -g -O1 -fsanitize=address,undefined \
    -Imain -isystem third_party/minimp3 test/test_core.c \
    main/{text,gbk_table,tags,lrc,decoder,library,stream}.c -lm -o "$exe"
"$exe"
bash test/run_ams.sh
bash test/run_spotify.sh
if [[ ${1:-} != core ]]; then
    python3 tools/generate_font.py --check
    bash test/preview.sh
fi
