cmake_minimum_required(VERSION 3.20)
project(nature_cam_backend LANGUAGES C)

if(NOT ESP_GSP_COMPONENT_DIR AND DEFINED ENV{ESP_GSP_COMPONENT_DIR})
    set(ESP_GSP_COMPONENT_DIR "$ENV{ESP_GSP_COMPONENT_DIR}")
endif()
if(NOT ESP_GSP_COMPONENT_DIR)
    foreach(candidate IN ITEMS
            "${CMAKE_CURRENT_LIST_DIR}/../../../managed_components/espressif__esp-gsp")
        get_filename_component(candidate "${candidate}" ABSOLUTE)
        if(EXISTS "${candidate}/tools/sim_bridge/CMakeLists.txt")
            set(ESP_GSP_COMPONENT_DIR "${candidate}")
            break()
        endif()
    endforeach()
endif()
if(NOT EXISTS "${ESP_GSP_COMPONENT_DIR}/tools/sim_bridge/CMakeLists.txt")
    message(FATAL_ERROR
        "Install espressif/esp-gsp first, or set ESP_GSP_COMPONENT_DIR")
endif()

add_subdirectory("${ESP_GSP_COMPONENT_DIR}/tools/sim_bridge" sim_bridge)
gsp_add_backend(nature_cam_backend
    SOURCES ../app_nature_cam.c ../nc_gallery.c ../nc_rename.c ../nc_share.c platform_pc.c
        ../../app_filters/nc_common.c ../../app_filters/nc_graphic.c ../../app_filters/nc_organic.c ../../app_filters/nc_ascii.c
    INCLUDE_DIRECTORIES ../include ../../app_filters/include ../../app_filters
    SCENES ../ui/main.json)
if(NOT MSVC)
    target_link_libraries(nature_cam_backend PRIVATE m)
endif()
