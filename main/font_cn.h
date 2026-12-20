#pragma once

#include "lvgl.h"

// Source Han Sans SC subsets. The 20 px font holds GB 2312, the common
// traditional characters of Big5 level 1, kana and Latin-1. The 28 px font
// holds GB 2312 level 1 and falls back to the 20 px one.
LV_FONT_DECLARE(font_cn_20)
LV_FONT_DECLARE(font_cn_28)
