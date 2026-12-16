cmake_minimum_required(VERSION 3.20)

project(GenJam LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# Match audio.cpp/build-cuda dynamic CRT (-MD) and Release optimization flags.
if (MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL" CACHE STRING "MSVC runtime library" FORCE)
endif()

if (DEFINED ENV{AUDIOCPP_ROOT} AND NOT "$ENV{AUDIOCPP_ROOT}" STREQUAL "")
    file(TO_CMAKE_PATH "$ENV{AUDIOCPP_ROOT}" _default_audiocpp_root)
else()
    get_filename_component(_default_audiocpp_root
        "${CMAKE_CURRENT_SOURCE_DIR}/../magenta-rt3-guitar/audio.cpp" ABSOLUTE)
endif()

set(AUDIOCPP_ROOT "${_default_audiocpp_root}"
    CACHE PATH "Path to audio.cpp repository root")
set(AUDIOCPP_BUILD_DIR "${AUDIOCPP_ROOT}/build-cuda"
    CACHE PATH "Path to audio.cpp CUDA CMake build directory")

if (DEFINED ENV{CUDA_PATH} AND NOT "$ENV{CUDA_PATH}" STREQUAL "")
    file(TO_CMAKE_PATH "$ENV{CUDA_PATH}" _default_cuda_root)
else()
    set(_default_cuda_root "C:/Program Files/NVIDIA GPU Computing Toolkit/CUDA/v12.8")
endif()

set(CUDA_TOOLKIT_ROOT "${_default_cuda_root}"
    CACHE PATH "Path to CUDA Toolkit root")

option(GENJAM_BUILD_APP "Build genjam executable linking against audio.cpp/build-cuda" ON)
option(GENJAM_BUILD_TESTS "Build standalone CPU unit test suite (test_genjam_unit)" ON)

set(GENJAM_COMMON_WIN_LIBS
    ole32
    oleaut32
    uuid
    avrt
    ksuser
    user32
    advapi32
    kernel32
)

function(genjam_apply_common_options target_name)
    target_compile_definitions(${target_name} PRIVATE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        _CRT_SECURE_NO_WARNINGS
    )
    if (MSVC)
        target_compile_options(${target_name} PRIVATE
            /utf-8
            /EHsc
            /permissive-
            /W3
            $<$<CONFIG:Release>:/O2 /Ob2 /DNDEBUG>
        )
    endif()
endfunction()

# ---------------------------------------------------------------------------
# Standalone CPU unit tests (NO audio.cpp or CUDA dependency)
# ---------------------------------------------------------------------------
if (GENJAM_BUILD_TESTS)
    add_executable(test_genjam_unit
        tests/test_genjam_unit.cpp
        src/dsp_analyzer.cpp
        src/demo_synth.cpp
        src/wav_io.cpp
        src/wasapi_audio.cpp
    )
    target_include_directories(test_genjam_unit PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
    )
    genjam_apply_common_options(test_genjam_unit)
    target_link_libraries(test_genjam_unit PRIVATE
        ${GENJAM_COMMON_WIN_LIBS}
    )

    enable_testing()
    add_test(NAME genjam_unit COMMAND test_genjam_unit)
endif()

# ---------------------------------------------------------------------------
# Main GenJam native executable (WASAPI + DSP Visualizer + CUDA Magenta RT3 + Web Server)
# ---------------------------------------------------------------------------
if (GENJAM_BUILD_APP)
    add_library(genjam_httplib STATIC
        "${AUDIOCPP_ROOT}/external/cpp-httplib/httplib.cpp"
    )
    target_include_directories(genjam_httplib PUBLIC
        "${AUDIOCPP_ROOT}/external/cpp-httplib"
    )
    target_compile_definitions(genjam_httplib PUBLIC
        _WIN32_WINNT=0x0A00
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        _CRT_SECURE_NO_WARNINGS
    )
    if (MSVC)
        target_compile_options(genjam_httplib PRIVATE
            /utf-8
            /EHsc
            /w
            $<$<CONFIG:Release>:/O2 /Ob2 /DNDEBUG>
        )
    endif()
    target_link_libraries(genjam_httplib PUBLIC ws2_32)

    add_executable(genjam
        src/main.cpp
        src/dsp_analyzer.cpp
        src/demo_synth.cpp
        src/wav_io.cpp
        src/wasapi_audio.cpp
        src/mrt3_engine.cpp
        src/genjam_controller.cpp
        src/web_server.cpp
    )
    target_include_directories(genjam PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${AUDIOCPP_ROOT}/include
        ${AUDIOCPP_ROOT}/external/ggml/include
        ${AUDIOCPP_ROOT}/external/cJSON
    )
    target_compile_definitions(genjam PRIVATE
        GGML_USE_CPU
        GGML_USE_CUDA
        CJSON_HIDE_SYMBOLS
        _WIN32_WINNT=0x0A00
    )
    genjam_apply_common_options(genjam)

    set(CUDA_LIB_DIR "${CUDA_TOOLKIT_ROOT}/lib/x64")

    target_link_libraries(genjam PRIVATE
        genjam_httplib
        "${AUDIOCPP_BUILD_DIR}/engine_runtime.lib"
        "${AUDIOCPP_BUILD_DIR}/ggml/src/ggml.lib"
        "${AUDIOCPP_BUILD_DIR}/ggml/src/ggml-cpu.lib"
        "${AUDIOCPP_BUILD_DIR}/ggml/src/ggml-cuda/ggml-cuda.lib"
        "${AUDIOCPP_BUILD_DIR}/ggml/src/ggml-base.lib"
        "${AUDIOCPP_BUILD_DIR}/external/sentencepiece/src/sentencepiece.lib"
        "${AUDIOCPP_BUILD_DIR}/cjson_vendor.lib"
        "${AUDIOCPP_BUILD_DIR}/yaml_vendor.lib"
        "${CUDA_LIB_DIR}/cublas.lib"
        "${CUDA_LIB_DIR}/cublasLt.lib"
        "${CUDA_LIB_DIR}/cuda.lib"
        "${CUDA_LIB_DIR}/cudart.lib"
        "${CUDA_LIB_DIR}/cufft.lib"
        "${CUDA_LIB_DIR}/cudadevrt.lib"
        vcomp.lib
        ${GENJAM_COMMON_WIN_LIBS}
        ws2_32
        shell32
    )
endif()
