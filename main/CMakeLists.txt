idf_component_register(
    SRCS "main.c" "board.c" "player.c" "ui.c" "cover.c" "decoder.c" "tags.c" "lrc.c"
         "library.c" "text.c" "gbk_table.c" "font_cn_20.c" "font_cn_28.c"
    INCLUDE_DIRS "." "../third_party/minimp3"
    PRIV_REQUIRES esp_board_manager gen_bmgr_codes gc4023 fatfs nvs_flash esp_timer esp_hw_support)

# minimp3 is a single public-domain header with a few unused helpers.
set_source_files_properties(decoder.c PROPERTIES COMPILE_OPTIONS "-Wno-unused-function")
