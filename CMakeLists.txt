cmake_minimum_required(VERSION 3.24)
project(CameraNonsenseFix LANGUAGES CXX)

add_library(CameraNonsenseFix SHARED
    src/dllmain.cpp
    src/debug_overlay.cpp
    src/game_settings.cpp
    src/game_settings.h
    src/overlay_state.h
)

target_link_libraries(CameraNonsenseFix PRIVATE
    user32
    gdi32
    version
)

target_compile_features(CameraNonsenseFix PRIVATE cxx_std_20)

set_target_properties(CameraNonsenseFix PROPERTIES
    PREFIX ""
    OUTPUT_NAME "CameraNonsenseFix"
)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/out")

target_link_options(CameraNonsenseFix PRIVATE
    -static-libgcc
    -static-libstdc++
    -static
)
