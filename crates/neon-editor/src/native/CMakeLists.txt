cmake_minimum_required(VERSION 3.20)
project(NeonGameplay LANGUAGES C CXX)
file(GLOB sources "src/*.c" "src/*.cpp" "src/*.cc" "src/*.cxx")
add_executable(neon_game host.cpp ${sources})
target_include_directories(neon_game PRIVATE src)
set_target_properties(neon_game PROPERTIES
    C_STANDARD 17 C_STANDARD_REQUIRED ON
    CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin")
if(MSVC)
    target_compile_options(neon_game PRIVATE /utf-8 /W3 /diagnostics:column)
else()
    target_compile_options(neon_game PRIVATE -Wall -Wextra -fdiagnostics-color=never)
endif()
