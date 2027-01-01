cmake_minimum_required(VERSION 3.25)

project(SpesEngine
    VERSION 0.15.4
    DESCRIPTION "Spes Engine: an open-source, cross-platform game engine"
    LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
    message(FATAL_ERROR "In-source builds are not supported. Use a preset: cmake --list-presets")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)

if(APPLE)
    # The Metal backend uses Objective-C++ in .mm files, compiled with ARC.
    enable_language(OBJCXX)
    set(CMAKE_OBJCXX_STANDARD 20)
    set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
    set(CMAKE_OBJCXX_EXTENSIONS OFF)
    add_compile_definitions(SPES_METAL_SHADERS=1)
    set(SPES_SHADER_EXT ".metallib")
else()
    set(SPES_SHADER_EXT ".spv")
endif()
add_compile_definitions(SPES_SHADER_EXT="${SPES_SHADER_EXT}")

option(SPES_BUILD_TESTS "Build unit tests" ON)
option(SPES_BUILD_TOOLS "Build command-line tools" ON)
option(SPES_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(SPES_FORCE_ASSERTS "Keep SPES_ASSERT enabled in non-Debug builds" OFF)
set(SPES_SANITIZERS "" CACHE STRING "Comma-separated sanitizers, e.g. address,undefined or thread")

# ThreadSanitizer suppressions for third-party GPU libraries (used by the GPU tests; see the file).
set(SPES_TSAN_SUPPRESSIONS "${CMAKE_CURRENT_SOURCE_DIR}/tests/tsan.supp")

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(SpesCompileOptions)
include(SpesModule)
include(SpesSlang)

if(SPES_SANITIZERS)
    if(MSVC)
        message(WARNING "SPES_SANITIZERS is only supported with GCC and Clang; ignoring.")
    else()
        add_compile_options(-fsanitize=${SPES_SANITIZERS} -fno-omit-frame-pointer)
        add_link_options(-fsanitize=${SPES_SANITIZERS})
        if(SPES_SANITIZERS MATCHES "undefined")
            # Engine code is built without RTTI, so UBSan's vptr check cannot work with it.
            add_compile_options(-fno-sanitize=vptr)
            add_link_options(-fno-sanitize=vptr)
        endif()
    endif()
endif()

if(SPES_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests/support)
endif()

add_subdirectory(engine)

if(SPES_BUILD_TOOLS)
    add_subdirectory(tools)
endif()

add_subdirectory(samples)

if(SPES_BUILD_TESTS)
    add_subdirectory(tests/gpu)
endif()
