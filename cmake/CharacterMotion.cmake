# Keep the worker private. It must run on machines without Python or pip.
set(worker_dir "${CMAKE_BINARY_DIR}/bin/character_studio/motion")
set(KIMODO_RUNTIME "$ENV{KIMODO_HOME}" CACHE PATH "Windows kimodo.cpp C ABI and GGML libraries")
function(motion_archive name url sha256)
    set(cache "${CMAKE_BINARY_DIR}/_deps/character-motion")
    file(MAKE_DIRECTORY "${cache}")
    set(archive "${cache}/${name}.zip")
    if(NOT EXISTS "${worker_dir}/python/${sha256}.stamp")
        file(DOWNLOAD "${url}" "${archive}" EXPECTED_HASH SHA256=${sha256} TLS_VERIFY ON)
        file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${worker_dir}/python")
        file(TOUCH "${worker_dir}/python/${sha256}.stamp")
    endif()
endfunction()

motion_archive(python https://www.python.org/ftp/python/3.11.9/python-3.11.9-embed-amd64.zip
    009d6bf7e3b2ddca3d784fa09f90fe54336d5b60f0e0f305c37f400bf83cfd3b)
motion_archive(numpy https://files.pythonhosted.org/packages/aa/44/9fe81ae1dcc29c531843852e2874080dc441338574ccc4306b39e2ff6e59/numpy-2.3.5-cp311-cp311-win_amd64.whl
    a414504bef8945eae5f2d7cb7be2d4af77c5d1cb5e20b296c2c25b61dff2900c)

# Face jobs use only the CPU interpreter and OpenCV's headless image/capture API.
# Keep the wheel notices with the private runtime. Models install on demand.
motion_archive(litert https://files.pythonhosted.org/packages/5d/02/85c6dafb13a3f0c2a280edcc7545463b6f8f7fe42a9389fa33167e9ddf7e/ai_edge_litert-2.5.0-cp311-cp311-win_amd64.whl
    9b1eb8ad3ed6d44f0753c5c66ab0fea70354303711c9640f861e5119e1d69b13)
motion_archive(opencv https://files.pythonhosted.org/packages/4a/90/b338326131ccb2aaa3c2c85d00f41822c0050139a4bfe723cfd95455bd2d/opencv_python_headless-4.13.0.92-cp37-abi3-win_amd64.whl
    77a82fe35ddcec0f62c15f2ba8a12ecc2ed4207c17b0902c7a3151ae29f37fb6)

# Build the CPU runtime on clean machines as well. Isolate upstream targets
# from the SDK and keep all third-party build outputs in this build tree.
function(build_motion_runtime)
    include(FetchContent)
    if(POLICY CMP0135)
        cmake_policy(SET CMP0135 NEW)
    endif()
    FetchContent_Declare(studio_ggml
        URL https://codeload.github.com/ggml-org/ggml/tar.gz/8c63e70982c95ceb862e3a1073a2c1beef75d60a
        URL_HASH SHA256=3d3db08fae0cb9b7b4f165ed2694c20a51ab5c4931a6dfe4367ce17d9492feef
        SOURCE_SUBDIR populate_only)
    FetchContent_Declare(studio_kimodo
        URL https://codeload.github.com/localai-org/kimodo.cpp/tar.gz/75ed52d2d3ec767a9bac79d11060b65d99f61a89
        URL_HASH SHA256=44cf430fdaffdf6d2719f6d57b51ea663978c80ba02a61bd1644a7d527521f3e
        SOURCE_SUBDIR populate_only)
    FetchContent_MakeAvailable(studio_ggml studio_kimodo)
    set(BUILD_SHARED_LIBS ON)
    set(KIMODO_GGML_SOURCE_DIR "${studio_ggml_SOURCE_DIR}" CACHE PATH "Kimodo GGML source" FORCE)
    set(KIMODO_BUILD_TESTS OFF)
    set(KIMODO_ENABLE_VULKAN OFF)
    set(GGML_OPENMP OFF)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${worker_dir}/cpp")
    add_subdirectory("${studio_kimodo_SOURCE_DIR}" "${studio_kimodo_BINARY_DIR}" EXCLUDE_FROM_ALL)
    set_target_properties(kimodo ggml ggml-base ggml-cpu PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${worker_dir}/cpp")
    configure_file("${studio_kimodo_SOURCE_DIR}/LICENSE" "${worker_dir}/cpp/LICENSE" COPYONLY)
    configure_file("${studio_kimodo_SOURCE_DIR}/NOTICE" "${worker_dir}/cpp/NOTICE" COPYONLY)
    configure_file("${studio_ggml_SOURCE_DIR}/LICENSE" "${worker_dir}/cpp/ggml-LICENSE" COPYONLY)
endfunction()

# Distribute the small CPU runtime and its notices. Weights stay in user storage.
if(EXISTS "${KIMODO_RUNTIME}/kimodo.dll")
    foreach(name kimodo.dll ggml.dll ggml-base.dll ggml-cpu.dll LICENSE NOTICE ggml-LICENSE)
        configure_file("${KIMODO_RUNTIME}/${name}" "${worker_dir}/cpp/${name}" COPYONLY)
    endforeach()
else()
    build_motion_runtime()
endif()
