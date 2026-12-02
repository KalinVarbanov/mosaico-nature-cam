idf_component_register(SRCS "nc_common.c" "nc_graphic.c" "nc_organic.c" "nc_ascii.c"
    INCLUDE_DIRS "include")
# Pixel loops dominate; keep them at -O2 even in size-optimised builds.
target_compile_options(${COMPONENT_LIB} PRIVATE -O2)
