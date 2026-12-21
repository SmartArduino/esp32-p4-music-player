# AirPlay 1 (RAOP) receiver from squeezelite-esp32 by philippe44 (MIT).
# raop_sink.c is replaced by the app's own sink (main/speaker_sink.c).
idf_component_register(SRCS "raop.c" "rtp.c" "util.c" "dmap_parser.c" "raop_port.c"
                       INCLUDE_DIRS "."
                       REQUIRES alac mbedtls lwip esp_netif pthread
                       PRIV_REQUIRES mdns esp_timer)
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -Wno-misleading-indentation -Wno-format
                       -Wno-unused-variable -Wno-unused-but-set-variable -Wno-unused-function
                       -Wno-maybe-uninitialized -Wno-incompatible-pointer-types -Wno-pointer-sign
                       -Wno-implicit-function-declaration -Wno-int-conversion)
