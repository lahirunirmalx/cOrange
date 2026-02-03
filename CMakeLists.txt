cmake_minimum_required(VERSION 3.10)
project(cOrange)

set(CMAKE_C_STANDARD 11)

find_package(PkgConfig REQUIRED)
pkg_check_modules(CURL REQUIRED libcurl)
pkg_check_modules(JSON_C REQUIRED json-c)
pkg_check_modules(SDL2 REQUIRED sdl2)
pkg_check_modules(SDL2TTF REQUIRED SDL2_ttf)
pkg_check_modules(SDL2IMAGE SDL2_image)

include_directories(
    ${CURL_INCLUDE_DIRS}
    ${JSON_C_INCLUDE_DIRS}
    ${SDL2_INCLUDE_DIRS}
    ${SDL2TTF_INCLUDE_DIRS}
    ${SDL2IMAGE_INCLUDE_DIRS}
)

add_executable(corange main_sdl.c orangehrm_client.c)

target_link_libraries(corange
    ${CURL_LIBRARIES}
    ${JSON_C_LIBRARIES}
    ${SDL2_LIBRARIES}
    ${SDL2TTF_LIBRARIES}
    pthread
)
if(SDL2IMAGE_FOUND)
    target_link_libraries(corange ${SDL2IMAGE_LIBRARIES})
    target_compile_definitions(corange PRIVATE USE_SDL_IMAGE=1)
endif()

# Optional: copy config template to build dir if config.json missing
if(NOT EXISTS ${CMAKE_SOURCE_DIR}/config.json)
    message(STATUS "config.json not found; copy config.json.template to config.json and edit")
endif()

file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/assets)
if(EXISTS ${CMAKE_SOURCE_DIR}/assets/icon.png)
    file(COPY ${CMAKE_SOURCE_DIR}/assets/icon.png DESTINATION ${CMAKE_BINARY_DIR}/assets)
endif()
