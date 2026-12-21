idf_component_register(
    SRCS "main.c" "board.c" "player.c" "ui.c" "cover.c" "decoder.c" "tags.c" "lrc.c"
         "library.c" "text.c" "gbk_table.c" "font_cn_20.c" "font_cn_28.c"
         "stream.c" "radio.c" "net.c" "airplay.c" "web.c"
         "spotify.c" "spotify_core.c" "ams.c" "ams_core.c"
    INCLUDE_DIRS "." "../third_party/minimp3"
    EMBED_TXTFILES "web/index.html"
    PRIV_REQUIRES esp_board_manager gen_bmgr_codes gc4023 fatfs nvs_flash esp_timer esp_hw_support
                  p4_wireless esp_wifi esp_netif esp_event esp_http_client esp_http_server mbedtls json bt
                  raop mdns)

# minimp3 is a single public-domain header with a few unused helpers.
set_source_files_properties(decoder.c stream.c PROPERTIES COMPILE_OPTIONS "-Wno-unused-function")
