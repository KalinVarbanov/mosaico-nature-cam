idf_component_register(SRCS "app_nature_cam.c" "nc_gallery.c" "nc_rename.c" "nc_share.c"
    INCLUDE_DIRS "include"
    REQUIRES esp-gsp app_filters)
include("${MOSAICO_UTILS_ROOT}/mosaico-tools/cmake/gsp_bundle.cmake")
mosaico_gsp_add_ui_bundle(${COMPONENT_LIB} "ui/main.json")
