#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
src="$PWD/managed_components/lvgl__lvgl"
out="${TMPDIR:-/tmp}/music-lvgl-$(id -u)"
mkdir -p "$out"
# Keep the many LVGL compile inputs on the Linux side of WSL.
if [ ! -d "$out/lvgl/src" ]; then cp -R "$src" "$out/lvgl"; fi
cp test/lv_conf.h "$out/lv_conf.h"
cmake -S "$out/lvgl" -B "$out/build" -G Ninja -DLV_CONF_PATH="$out/lv_conf.h" \
  -DLV_CONF_BUILD_DISABLE_EXAMPLES=ON -DLV_CONF_BUILD_DISABLE_DEMOS=ON \
  -DLV_CONF_BUILD_DISABLE_THORVG_INTERNAL=ON
cmake --build "$out/build" --target lvgl -j 8
