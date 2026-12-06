cmake_minimum_required(VERSION 3.24)
project(CameraNonsenseFix LANGUAGES C CXX)

include(FetchContent)

set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    minhook
    GIT_REPOSITORY https://github.com/TsudaKageyu/minhook.git
    GIT_TAG v1.3.4
)
FetchContent_MakeAvailable(minhook)

add_library(CameraNonsenseFix SHARED
    src/dllmain.cpp
    src/debug_overlay.cpp
    src/game_settings.cpp
    src/game_settings.h
    src/native_hooks.cpp
    src/native_hooks.h
    src/native_log.cpp
    src/native_log.h
    src/overlay_state.h
)

target_link_libraries(CameraNonsenseFix PRIVATE
    minhook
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
