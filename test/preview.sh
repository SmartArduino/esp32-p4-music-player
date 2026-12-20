#!/usr/bin/env bash
# Renders the UI on the host and drives it with pointer events.
# Needs GCC, CMake, Ninja, libpng-dev and managed_components/lvgl__lvgl
# (fetched by idf.py reconfigure or idf.py build).
set -eu
cd "$(dirname "$0")/.."
cache="${TMPDIR:-/tmp}/music-lvgl-$(id -u)"
lib="$cache/build/lib/liblvgl.a"
if [[ ! -f $lib ]] || ! cmp -s test/lv_conf.h "$cache/lv_conf.h"; then
    bash test/prepare_lvgl.sh
fi
mkdir -p docs
exe=$(mktemp "$cache/preview.XXXXXXXX")
trap 'rm -f -- "$exe"' EXIT
"${CC:-gcc}" -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -O1 \
    -DLV_CONF_INCLUDE_SIMPLE -DLV_LVGL_H_INCLUDE_SIMPLE \
    -Imain -I"$cache/lvgl" -I"$cache" \
    test/preview.c main/{ui,cover,lrc,text,gbk_table,font_cn_20,font_cn_28}.c "$lib" -lm -lpng -o "$exe"
"$exe"
