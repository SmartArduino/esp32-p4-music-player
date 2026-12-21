cmake_minimum_required(VERSION 3.16)

set(ESPP4A "${CMAKE_CURRENT_LIST_DIR}/third_party/ESPP4-A")
if(NOT EXISTS "${ESPP4A}/components/espp4_a_boards")
    message(FATAL_ERROR "Missing ESPP4-A board files. Run: git submodule update --init")
endif()

set(BMGR "${ESPP4A}/examples/lcd_lvgl/components/gen_bmgr_codes")
set(EXTRA_COMPONENT_DIRS "${ESPP4A}/components/p4_wireless" "${ESPP4A}/components/gc4023" "${BMGR}")
set(SDKCONFIG_DEFAULTS "sdkconfig.defaults;${BMGR}/board_manager.defaults")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(MINIMAL_BUILD ON)
set(PROJECT_VER "0.2.0")
project(music)
