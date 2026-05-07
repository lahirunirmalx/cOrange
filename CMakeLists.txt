cmake_minimum_required(VERSION 3.14)
project(cOrange CXX C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)

find_package(PkgConfig REQUIRED)
pkg_check_modules(CURL REQUIRED libcurl)
pkg_check_modules(JSON_C REQUIRED json-c)
pkg_check_modules(SDL2 REQUIRED sdl2)

# --- LVGL ---
# Tell LVGL to use the lv_conf.h we ship in this repo and enable SDL backend.
set(LV_CONF_PATH "${CMAKE_SOURCE_DIR}/lv_conf.h" CACHE FILEPATH "" FORCE)
set(LV_CONF_INCLUDE_SIMPLE OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    lvgl
    GIT_REPOSITORY https://github.com/lvgl/lvgl.git
    GIT_TAG v9.4.0
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(lvgl)

# LVGL needs SDL2 headers for its built-in SDL display/input drivers.
target_include_directories(lvgl PUBLIC ${SDL2_INCLUDE_DIRS})

# --- smooth_ui_toolkit ---
set(SMOOTH_UI_TOOLKIT_BUILD_EXAMPLE OFF CACHE BOOL "" FORCE)
set(SMOOTH_UI_TOOLKIT_BUILD_TEST OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    smooth_ui_toolkit
    GIT_REPOSITORY https://github.com/lahirunirmalx/smooth_ui_toolkit.git
    GIT_TAG main
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(smooth_ui_toolkit)
target_link_libraries(smooth_ui_toolkit PUBLIC lvgl)

# --- cOrange executable ---
add_executable(corange
    main.cpp
    orangehrm_client.c
)

target_include_directories(corange PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CURL_INCLUDE_DIRS}
    ${JSON_C_INCLUDE_DIRS}
    ${SDL2_INCLUDE_DIRS}
)

target_link_libraries(corange PRIVATE
    smooth_ui_toolkit
    lvgl
    ${CURL_LIBRARIES}
    ${JSON_C_LIBRARIES}
    ${SDL2_LIBRARIES}
    pthread
)

if(NOT EXISTS ${CMAKE_SOURCE_DIR}/config.json)
    message(STATUS "config.json not found; copy config.json.template to config.json and edit")
endif()

file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/assets)
if(EXISTS ${CMAKE_SOURCE_DIR}/assets/icon.png)
    file(COPY ${CMAKE_SOURCE_DIR}/assets/icon.png DESTINATION ${CMAKE_BINARY_DIR}/assets)
endif()
