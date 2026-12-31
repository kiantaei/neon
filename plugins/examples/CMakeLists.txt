# =============================================================================
# NEON Plugin Examples — build the two sample plugins with CMake
# =============================================================================
# From this folder:
#   cmake -S . -B build && cmake --build build
# On Windows (MSVC) this produces double_jump.dll / speed_boost.dll; on
# Linux double_jump.so / speed_boost.so. Copy the built library into your
# game's plugins/ folder and enable it in logic/plugins.json.
# Full tutorial: docs/PLUGINS.md
# =============================================================================
cmake_minimum_required(VERSION 3.20)
project(NeonPluginExamples LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# The single public SDK header every plugin is built against.
set(NEON_SDK_INCLUDE "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk/include")

foreach(plugin double_jump speed_boost)
    add_library(${plugin} SHARED ${plugin}.cpp)
    target_include_directories(${plugin} PRIVATE "${NEON_SDK_INCLUDE}")
    target_compile_definitions(${plugin} PRIVATE NEON_PLUGIN_EXPORTS)
    set_target_properties(${plugin} PROPERTIES
        OUTPUT_NAME ${plugin}
        PREFIX "")
endforeach()
