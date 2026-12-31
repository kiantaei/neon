# =============================================================================
# NEON Engine - root build file
# =============================================================================
# Modular, header-friendly C++20 engine. Every subsystem under engine/ is
# compiled into a single static library `neon_engine`, which the `neon` CLI
# and the test runner link against. No GUI dependency is required anywhere.
# =============================================================================

cmake_minimum_required(VERSION 3.20)

project(NEON
    VERSION 0.1.1
    DESCRIPTION "NEON Engine - a modular next-generation C++ game engine"
    LANGUAGES CXX)

# ---- Standard / warnings -----------------------------------------------------
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

if(MSVC)
    add_compile_options(/W3 /permissive- /EHsc)
else()
    add_compile_options(-Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
endif()

# Turn warnings into errors in Release to keep the codebase honest.
option(NEON_WERROR "Treat warnings as errors" OFF)
if(NEON_WERROR AND NOT MSVC)
    add_compile_options(-Werror)
endif()

option(NEON_BUILD_TESTS "Build the test runner" ON)
option(NEON_BUILD_SAMPLES "Build the validation sample" ON)
option(NEON_BUILD_GAMES
    "Build the Windows-only OpenGL game executables (legacy samples, not shipped in releases)"
    OFF)

# ---- Engine library ---------------------------------------------------------
file(GLOB_RECURSE NEON_ENGINE_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/engine/*.cpp")

add_library(neon_engine STATIC
    ${NEON_ENGINE_SOURCES}
    "${CMAKE_SOURCE_DIR}/third_party/stb/stb_image.cpp")
target_include_directories(neon_engine PUBLIC "${CMAKE_SOURCE_DIR}/engine")
target_include_directories(neon_engine PUBLIC "${CMAKE_SOURCE_DIR}/sdk/include")
target_include_directories(neon_engine PRIVATE "${CMAKE_SOURCE_DIR}/third_party/stb")
target_compile_features(neon_engine PUBLIC cxx_std_20)
find_package(Vulkan QUIET)
find_program(NEON_GLSLANG NAMES glslang glslangValidator HINTS "$ENV{VULKAN_SDK}/Bin")
if(Vulkan_FOUND AND NEON_GLSLANG)
    set(NEON_SHADER "${CMAKE_CURRENT_BINARY_DIR}/neon_shader.h")
    add_custom_command(OUTPUT "${NEON_SHADER}"
        COMMAND "${NEON_GLSLANG}" -V "${CMAKE_SOURCE_DIR}/engine/render/vulkan.comp"
                --vn neon_shader -o "${NEON_SHADER}"
        DEPENDS engine/render/vulkan.comp VERBATIM)
    target_sources(neon_engine PRIVATE "${NEON_SHADER}")
    target_include_directories(neon_engine PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_compile_definitions(neon_engine PRIVATE NEON_VULKAN)
    target_link_libraries(neon_engine PRIVATE Vulkan::Vulkan)
    if(MSVC)
        # A Vulkan-enabled CLI should still launch on Windows without a GPU driver.
        target_link_options(neon_engine INTERFACE /DELAYLOAD:vulkan-1.dll)
        target_link_libraries(neon_engine PRIVATE delayimp)
    endif()
endif()

find_package(Threads REQUIRED)
target_link_libraries(neon_engine PUBLIC Threads::Threads)

# ---- CLI ---------------------------------------------------------------------
add_executable(neon
    tools/neon-cli/main.cpp
    tools/neon-cli/cli.cpp
    tools/neon-cli/dashboard.cpp)
target_link_libraries(neon PRIVATE neon_engine)
if(WIN32)
    target_link_libraries(neon PRIVATE winmm)
endif()
target_include_directories(neon PRIVATE "${CMAKE_SOURCE_DIR}/engine")
target_compile_definitions(neon PRIVATE
    NEON_ENGINE_VERSION="${PROJECT_VERSION}"
    NEON_CMAKE_VERSION="${CMAKE_VERSION}")

# ---- Tests -------------------------------------------------------------------
if(NEON_BUILD_TESTS)
    enable_testing()
    file(GLOB_RECURSE NEON_TEST_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_SOURCE_DIR}/tests/*.cpp")
    add_executable(neon_tests
        ${NEON_TEST_SOURCES}
        "${CMAKE_SOURCE_DIR}/third_party/catch2/catch_amalgamated.cpp")
    target_include_directories(neon_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/engine"
        "${CMAKE_SOURCE_DIR}/third_party/catch2")
    target_compile_definitions(neon_tests PRIVATE
        NEON_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    target_link_libraries(neon_tests PRIVATE neon_engine)
    add_test(NAME neon_tests COMMAND neon_tests)
    add_test(NAME neon_cli_version COMMAND neon --version)
    add_test(NAME neon_cli_doctor_json COMMAND neon doctor --json)
    add_test(NAME neon_physics_profile_json COMMAND neon physics profile --json)
    add_test(NAME neon_scene_validate COMMAND neon scene validate "${CMAKE_SOURCE_DIR}/tests/data/valid.scene.json" --json)
    add_test(NAME neon_assets_validate COMMAND neon assets validate "${CMAKE_SOURCE_DIR}/tests/data" --json)
    add_test(NAME neon_audio_profile_json COMMAND neon audio profile --json)
    add_test(NAME neon_ai_profile_json COMMAND neon ai profile --json)
    add_test(NAME neon_dashboard_json COMMAND neon dashboard --json)
    set_tests_properties(neon_cli_version PROPERTIES PASS_REGULAR_EXPRESSION "NEON Engine")
    set_tests_properties(neon_cli_doctor_json PROPERTIES PASS_REGULAR_EXPRESSION "engine_version")
    set_tests_properties(neon_physics_profile_json PROPERTIES PASS_REGULAR_EXPRESSION "contact_pairs")
    set_tests_properties(neon_scene_validate PROPERTIES PASS_REGULAR_EXPRESSION "\"valid\": true")
    set_tests_properties(neon_assets_validate PROPERTIES PASS_REGULAR_EXPRESSION "\"valid\": true")
    set_tests_properties(neon_audio_profile_json PROPERTIES PASS_REGULAR_EXPRESSION "buffers_rendered")
    set_tests_properties(neon_ai_profile_json PROPERTIES PASS_REGULAR_EXPRESSION "astar_queries")
    set_tests_properties(neon_dashboard_json PROPERTIES PASS_REGULAR_EXPRESSION "dashboard.snapshot")
endif()

# ---- Validation sample -------------------------------------------------------
if(NEON_BUILD_SAMPLES)
    add_executable(EngineValidation samples/EngineValidation/main.cpp)
    target_link_libraries(EngineValidation PRIVATE neon_engine)
    target_include_directories(EngineValidation PRIVATE "${CMAKE_SOURCE_DIR}/engine")
    if(NEON_BUILD_TESTS)
        add_test(NAME engine_validation_cpu COMMAND EngineValidation)
    endif()
endif()

# ---- Game simulation library (platform-independent) --------------------------
add_library(neon_game_sim STATIC game/neon_game.cpp)
target_link_libraries(neon_game_sim PUBLIC neon_engine)
target_include_directories(neon_game_sim PUBLIC
    "${CMAKE_SOURCE_DIR}/engine"
    "${CMAKE_SOURCE_DIR}")

if(NEON_BUILD_TESTS)
    target_sources(neon_tests PRIVATE game/neon_game.cpp)
    target_include_directories(neon_tests PRIVATE "${CMAKE_SOURCE_DIR}")
endif()

# ---- GPU Renderer 2.0 (Windows + OpenGL 3.3 HDR PBR) ---------------------------
# Only the legacy Windows-only game executables link this library, so it follows
# the same NEON_BUILD_GAMES switch and stays out of the portable build.
if(WIN32 AND NEON_BUILD_GAMES)
    add_library(neon_gpu STATIC
        gpu/gl33.cpp
        gpu/renderer.cpp)
    target_link_libraries(neon_gpu PUBLIC neon_engine opengl32 gdi32 user32)
    target_include_directories(neon_gpu PUBLIC
        "${CMAKE_SOURCE_DIR}/engine"
        "${CMAKE_SOURCE_DIR}/gpu"
        "${CMAKE_SOURCE_DIR}")
endif()

# ---- NEON: GRAND CITY open-world simulation & game -----------------------------
add_library(neon_grand_city_sim STATIC game/grand_city/grand_city_sim.cpp)
target_link_libraries(neon_grand_city_sim PUBLIC neon_engine)
target_include_directories(neon_grand_city_sim PUBLIC
    "${CMAKE_SOURCE_DIR}/engine"
    "${CMAKE_SOURCE_DIR}")

if(NEON_BUILD_TESTS)
    target_link_libraries(neon_tests PRIVATE neon_grand_city_sim)
    target_include_directories(neon_tests PRIVATE "${CMAKE_SOURCE_DIR}")
endif()

if(WIN32 AND NEON_BUILD_GAMES)
    add_executable(neon_grand_city
        game/grand_city/main.cpp
        game/grand_city/grand_city_view.cpp
        game/grand_city/grand_city_audio.cpp)
    target_link_libraries(neon_grand_city PRIVATE neon_grand_city_sim neon_gpu winmm opengl32 gdi32 user32)
    target_include_directories(neon_grand_city PRIVATE
        "${CMAKE_SOURCE_DIR}/engine"
        "${CMAKE_SOURCE_DIR}/gpu"
        "${CMAKE_SOURCE_DIR}")
    if(NEON_BUILD_TESTS)
        add_test(NAME neon_grand_city_selftest COMMAND neon_grand_city --selftest)
        set_tests_properties(neon_grand_city_selftest PROPERTIES PASS_REGULAR_EXPRESSION "\"passed\": true")
    endif()
endif()

# ---- Playable game: NEON: NIGHT RUN (Windows + OpenGL 3.3) ---------------------
if(WIN32 AND NEON_BUILD_GAMES)
    add_executable(neon_night_run
        game/main.cpp
        game/gl_core.cpp
        game/gl_renderer.cpp)
    target_link_libraries(neon_night_run PRIVATE neon_game_sim opengl32 gdi32 user32)
    target_include_directories(neon_night_run PRIVATE
        "${CMAKE_SOURCE_DIR}/engine"
        "${CMAKE_SOURCE_DIR}")
    if(NEON_BUILD_TESTS)
        add_test(NAME neon_night_run_selftest COMMAND neon_night_run --selftest)
        set_tests_properties(neon_night_run_selftest PROPERTIES PASS_REGULAR_EXPRESSION "\"passed\": true")
    endif()
endif()

# ---- Summary -----------------------------------------------------------------
message(STATUS "NEON Engine ${NEON_VERSION}")
message(STATUS "  Build type : ${CMAKE_BUILD_TYPE}")
message(STATUS "  C++        : ${CMAKE_CXX_STANDARD}")
message(STATUS "  Tests      : ${NEON_BUILD_TESTS}")
message(STATUS "  Samples    : ${NEON_BUILD_SAMPLES}")
message(STATUS "  Games      : ${NEON_BUILD_GAMES}")
