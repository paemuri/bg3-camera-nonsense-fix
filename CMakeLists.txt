cmake_minimum_required(VERSION 3.24)
project(CoopCameraGuard LANGUAGES CXX)

add_library(CoopCameraGuard SHARED
    src/dllmain.cpp
)

target_compile_features(CoopCameraGuard PRIVATE cxx_std_20)

set_target_properties(CoopCameraGuard PROPERTIES
    PREFIX ""
    OUTPUT_NAME "CoopCameraGuard"
)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/out")

target_link_options(CoopCameraGuard PRIVATE
    -static-libgcc
    -static-libstdc++
    -static
)
