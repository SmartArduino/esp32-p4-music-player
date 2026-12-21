#!/bin/bash
# Host tests for main/spotify_core.c. Needs GCC and the cJSON source that
# ships with ESP-IDF (WSL or Linux).
set -euo pipefail
cd "$(dirname "$0")/.."
cjson=${IDF_PATH:-/mnt/c/Espressif/v5.5.3/esp-idf}/components/json/cJSON
if [[ ! -f $cjson/cJSON.c ]]; then
    echo "spotify: skipped, no cJSON in $cjson (set IDF_PATH to an ESP-IDF checkout)"
    exit 0
fi
exe=$(mktemp "${TMPDIR:-/tmp}/music-spotify.XXXXXXXX")
trap 'rm -f -- "$exe"' EXIT
gcc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -g -O1 -fsanitize=address,undefined \
    -Imain -isystem "$cjson" test/test_spotify.c main/spotify_core.c "$cjson/cJSON.c" -lm -o "$exe"
"$exe"
