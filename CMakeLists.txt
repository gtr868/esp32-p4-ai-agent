# The following lines of boilerplate have to be in your project's
# CMakeLists.txt in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(p4_jarvis)

# Propagate esp_driver_ppa headers to consumers of lvgl_private.h (e.g. esp_lv_decoder) when LV_USE_PPA=y
if(TARGET __idf_lvgl__lvgl AND TARGET __idf_esp_driver_ppa)
    target_link_libraries(__idf_lvgl__lvgl PUBLIC __idf_esp_driver_ppa)
endif()
