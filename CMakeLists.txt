cmake_minimum_required(VERSION 3.22)
project(character_studio VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(NaneTools CONFIG REQUIRED)
include(CTest)

add_library(character_studio_authoring STATIC
    src/character_ai_bridge.cpp
    src/character_hair_motion.cpp
    src/character_game_mesh.cpp
    src/character_blender_hair.cpp
    src/character_package.cpp
    src/character_paint_projection.cpp
    src/character_strand_groom.cpp
    src/character_surface_picker.cpp
    src/character_wardrobe_mesh.cpp
    src/character_wardrobe_textures.cpp
)
target_include_directories(character_studio_authoring PUBLIC src)
target_link_libraries(character_studio_authoring PUBLIC nane::engine PRIVATE winhttp meshoptimizer)
nane_apply_cxx_warning_flags(character_studio_authoring)

add_executable(nane_character_studio
    src/character_studio_application.cpp
    src/character_studio_main.cpp
    src/character_studio_shell.cpp
    resources/nane_character_studio.rc
)
target_link_libraries(nane_character_studio PRIVATE character_studio_authoring nane::studio)
nane_configure_host(nane_character_studio)

add_custom_target(character_studio_assets
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/assets" "${CMAKE_BINARY_DIR}/bin/character_studio"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/characters" "${CMAKE_BINARY_DIR}/bin/character_studio/examples/characters"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/LICENSES" "${CMAKE_BINARY_DIR}/bin/character_studio/LICENSES"
    VERBATIM)
add_dependencies(nane_character_studio character_studio_assets nane_runtime_assets)

if(BUILD_TESTING)
    add_executable(nane_character_suite_tests tests/character_suite_tests.cpp)
    target_link_libraries(nane_character_suite_tests PRIVATE character_studio_authoring shell32)
    set_target_properties(nane_character_suite_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
    nane_apply_cxx_warning_flags(nane_character_suite_tests)
    add_dependencies(nane_character_suite_tests nane_character_studio)
    add_test(NAME nane_character_suite_tests COMMAND nane_character_suite_tests)
endif()
