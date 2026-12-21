# Apple ALAC decoder (Apache 2.0, see APPLE_LICENSE.txt) + C wrapper.
idf_component_register(SRCS "ALACDecoder.cpp" "ALACBitUtilities.c" "ag_dec.c" "dp_dec.c"
                            "matrix_dec.c" "EndianPortable.c" "alac_wrapper.cpp"
                       INCLUDE_DIRS ".")
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -Wno-unused-variable -Wno-unused-but-set-variable
                       -Wno-implicit-fallthrough -Wno-sign-compare -Wno-maybe-uninitialized)
