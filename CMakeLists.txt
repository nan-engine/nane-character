cmake_minimum_required(VERSION 3.22)
project(character_studio VERSION 0.1.4 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(NaneTools CONFIG REQUIRED)
find_package(NaneUiKit 1.1 CONFIG QUIET HINTS "${CMAKE_CURRENT_SOURCE_DIR}/../nane-ui-kit" "${NaneTools_DIR}/../ui-kit")
if(NOT NaneUiKit_FOUND)
    include(FetchContent)
    if(POLICY CMP0135)
        cmake_policy(SET CMP0135 NEW)
    endif()
    # Nane UI Kit 1.1.0 for standalone checkouts and older SDKs.
    FetchContent_Declare(nane_ui_kit
        URL https://codeload.github.com/nan-engine/nane-ui-kit/tar.gz/2790c70c5730597f67d848c2c367199ac4b3575a
        URL_HASH SHA256=49fc276db6aaf98b068958762161337b1eb104ae363d21dcd385a6c416a60d7b)
    FetchContent_MakeAvailable(nane_ui_kit)
    set(NaneUiKit_DIR "${nane_ui_kit_SOURCE_DIR}")
    find_package(NaneUiKit 1.1 CONFIG REQUIRED NO_DEFAULT_PATH)
endif()
include(CTest)
include(cmake/CharacterMotion.cmake)

add_library(character_studio_authoring STATIC
    src/character_ai_bridge.cpp
    src/character_hair_motion.cpp
    src/character_game_mesh.cpp
    src/character_gnm_head.cpp
    src/character_blender_hair.cpp
    src/character_package.cpp
    src/imported_character.cpp
    src/imported_publication.cpp
    src/character_paint_projection.cpp
    src/character_strand_groom.cpp
    src/character_surface_picker.cpp
    src/character_wardrobe_mesh.cpp
    src/character_wardrobe_textures.cpp
    src/studio_grid.cpp
)
target_include_directories(character_studio_authoring PUBLIC src)
target_link_libraries(character_studio_authoring PUBLIC nane::engine PRIVATE winhttp meshoptimizer)
nane_apply_cxx_warning_flags(character_studio_authoring)

add_executable(nane_character_studio
    src/character_studio_application.cpp
    src/character_studio_main.cpp
    src/character_performance.cpp
    src/character_studio_shell.cpp
    src/character_trash.cpp
    src/studio_motion.cpp
    src/studio_views.cpp
    resources/nane_character_studio.rc
)
target_link_libraries(nane_character_studio PRIVATE nane::ui_kit character_studio_authoring nane::studio)
if(WIN32)
    target_link_libraries(nane_character_studio PRIVATE comdlg32 dxgi shell32)
endif()
# A newer local kit must take precedence over any compatibility headers in the SDK.
target_include_directories(nane_character_studio BEFORE PRIVATE "${NaneUiKit_DIR}/include")
nane_configure_host(nane_character_studio)

add_custom_target(character_studio_assets
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/scripts/motion" "${worker_dir}"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/assets" "${CMAKE_BINARY_DIR}/bin/character_studio"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/characters" "${CMAKE_BINARY_DIR}/bin/character_studio/examples/characters"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/LICENSES" "${CMAKE_BINARY_DIR}/bin/character_studio/LICENSES"
    VERBATIM)
add_dependencies(nane_character_studio character_studio_assets nane_runtime_assets)
if(TARGET kimodo)
    add_dependencies(nane_character_studio kimodo)
endif()

if(BUILD_TESTING)
    add_executable(nane_character_suite_tests tests/character_suite_tests.cpp)
    target_link_libraries(nane_character_suite_tests PRIVATE character_studio_authoring shell32)
    set_target_properties(nane_character_suite_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
    nane_apply_cxx_warning_flags(nane_character_suite_tests)
    add_dependencies(nane_character_suite_tests nane_character_studio)
    add_test(NAME nane_character_suite_tests COMMAND nane_character_suite_tests)
    add_test(NAME nane_character_motion_tests
        COMMAND "${worker_dir}/python/python.exe" -I -B -X utf8
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/motion_workflow.py" "${worker_dir}")
    add_test(NAME nane_character_face_tests
        COMMAND "${worker_dir}/python/python.exe" -I -B -X utf8
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/face_workflow.py" "${worker_dir}")
endif()
