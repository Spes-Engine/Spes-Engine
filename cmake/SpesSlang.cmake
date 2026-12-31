# Slang shader compiler (Apache-2.0 with LLVM exception).
#
# Finds or downloads slangc and defines spes_compile_slang(). Sets SPES_SLANGC_EXECUTABLE (empty when no
# compiler is available, in which case shader-dependent targets and tests are skipped).
#
# Lookup order:
#   1. -DSPES_SLANGC=<path>                (cache variable)
#   2. the SPES_SLANGC environment variable
#   3. the pinned release below, downloaded and SHA-256 verified (Linux x86-64, Windows x86-64 and
#      macOS x86-64/arm64 hosts; disable with -DSPES_FETCH_SLANG=OFF)
#   4. slangc on PATH
#
# -DSPES_REQUIRE_SLANG=ON turns "no slangc found" into a configure error. CI uses it so shader tests
# can never be skipped silently.
#
# To update the pinned release: pick one at https://github.com/shader-slang/slang/releases, download the
# linux-x86_64 and windows-x86_64 archives, and update the version and both hashes below
# (see third_party/README.md).
include(FetchContent)

set(SPES_SLANG_VERSION "2026.24.2")
set(SPES_SLANG_LINUX_X64_HASH "3f44ec49175057f46ec4391d632c0ee32088e44c84b621694f744684cf39bafc")
set(SPES_SLANG_WINDOWS_X64_HASH "fb138ece3d9d67ecd34006a19cd08e60e089e3bbe2fab6949f6ae7f09bada757")
set(SPES_SLANG_MACOS_X64_HASH "dab1be5481d2cba650f731d48a93b25d3aee818393504a2be705a413465f90e0")
set(SPES_SLANG_MACOS_ARM64_HASH "e32ec16326f23a1fe707d8006c185497f74e85075645ecf87c628d7d7b1f362f")

set(SPES_SLANGC "" CACHE FILEPATH "Path to the slangc executable (empty: environment, pinned download, then PATH)")
option(SPES_FETCH_SLANG "Download the pinned Slang release when no slangc path is given" ON)
option(SPES_REQUIRE_SLANG "Fail the configure step when no slangc can be found" OFF)

set(SPES_SLANGC_EXECUTABLE "")
if(SPES_SLANGC)
    set(SPES_SLANGC_EXECUTABLE "${SPES_SLANGC}")
elseif(DEFINED ENV{SPES_SLANGC} AND NOT "$ENV{SPES_SLANGC}" STREQUAL "")
    set(SPES_SLANGC_EXECUTABLE "$ENV{SPES_SLANGC}")
elseif(SPES_FETCH_SLANG)
    if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
        set(_slang_asset "slang-${SPES_SLANG_VERSION}-linux-x86_64.tar.gz")
        set(_slang_hash "${SPES_SLANG_LINUX_X64_HASH}")
        set(_slang_exe "slangc")
    elseif(CMAKE_HOST_WIN32 AND CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
        set(_slang_asset "slang-${SPES_SLANG_VERSION}-windows-x86_64.zip")
        set(_slang_hash "${SPES_SLANG_WINDOWS_X64_HASH}")
        set(_slang_exe "slangc.exe")
    elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
        if(CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "arm64|aarch64")
            set(_slang_asset "slang-${SPES_SLANG_VERSION}-macos-aarch64.tar.gz")
            set(_slang_hash "${SPES_SLANG_MACOS_ARM64_HASH}")
        else()
            set(_slang_asset "slang-${SPES_SLANG_VERSION}-macos-x86_64.tar.gz")
            set(_slang_hash "${SPES_SLANG_MACOS_X64_HASH}")
        endif()
        set(_slang_exe "slangc")
    endif()

    if(_slang_asset)
        FetchContent_Declare(slang
            URL "https://github.com/shader-slang/slang/releases/download/v${SPES_SLANG_VERSION}/${_slang_asset}"
            URL_HASH "SHA256=${_slang_hash}"
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
        FetchContent_MakeAvailable(slang)
        set(SPES_SLANGC_EXECUTABLE "${slang_SOURCE_DIR}/bin/${_slang_exe}")
    endif()
endif()

if(NOT SPES_SLANGC_EXECUTABLE)
    find_program(_spes_slangc_on_path NAMES slangc slangc.exe)
    if(_spes_slangc_on_path)
        set(SPES_SLANGC_EXECUTABLE "${_spes_slangc_on_path}")
    endif()
endif()

if(SPES_SLANGC_EXECUTABLE AND NOT EXISTS "${SPES_SLANGC_EXECUTABLE}")
    message(WARNING "slangc not found at ${SPES_SLANGC_EXECUTABLE}")
    set(SPES_SLANGC_EXECUTABLE "")
endif()

if(SPES_SLANGC_EXECUTABLE)
    message(STATUS "Slang compiler: ${SPES_SLANGC_EXECUTABLE}")
elseif(SPES_REQUIRE_SLANG)
    message(FATAL_ERROR "No slangc found and SPES_REQUIRE_SLANG is ON. Pass -DSPES_SLANGC=/path/to/slangc "
                        "or allow the pinned download (-DSPES_FETCH_SLANG=ON).")
else()
    message(STATUS "No slangc found; shaders will not be built and shader tests will be skipped. "
                   "Pass -DSPES_SLANGC=/path/to/slangc to enable them.")
endif()

# spes_compile_slang(<target>
#     SOURCES <.slang files, relative to the current source dir or absolute...>
#     OUTPUT_DIR <directory>)
#
# Compiles each Slang file to SPIR-V 1.5 (<name>.spv in OUTPUT_DIR) on Linux/Windows, or to MSL and
# a Metal 3 library (<name>.metallib in OUTPUT_DIR) on macOS, and groups them under one target.
# Every [shader("...")] entry point in a file ends up in the same module. Call it only when
# SPES_SLANGC_EXECUTABLE is set.
function(spes_compile_slang target)
    cmake_parse_arguments(ARG "" "OUTPUT_DIR" "SOURCES" ${ARGN})

    if(NOT ARG_SOURCES)
        message(FATAL_ERROR "spes_compile_slang(${target}): SOURCES is required")
    endif()
    if(NOT ARG_OUTPUT_DIR)
        message(FATAL_ERROR "spes_compile_slang(${target}): OUTPUT_DIR is required")
    endif()
    if(NOT SPES_SLANGC_EXECUTABLE)
        message(FATAL_ERROR "spes_compile_slang(${target}): no slangc is available (see cmake/SpesSlang.cmake)")
    endif()

    set(outputs)
    set(bindlessHeader "${CMAKE_SOURCE_DIR}/engine/render/shaders/spes_bindless.slang")
    set(extraDepends "")
    if(EXISTS "${bindlessHeader}")
        list(APPEND extraDepends "${bindlessHeader}")
    endif()

    foreach(source IN LISTS ARG_SOURCES)
        get_filename_component(sourceAbsolute "${source}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
        if(NOT EXISTS "${sourceAbsolute}")
            message(FATAL_ERROR "spes_compile_slang(${target}): source not found: ${sourceAbsolute}")
        endif()
        get_filename_component(stem "${source}" NAME_WE)
        if(APPLE)
            set(msl "${ARG_OUTPUT_DIR}/${stem}.metal")
            set(air "${ARG_OUTPUT_DIR}/${stem}.air")
            set(output "${ARG_OUTPUT_DIR}/${stem}.metallib")
            set(workgroup "${ARG_OUTPUT_DIR}/${stem}.workgroup")
            # Metal's .metallib does not carry [numthreads] metadata. Record the X dimension so
            # MetalCommandList::dispatch() launches the same workgroup size as Vulkan.
            file(READ "${sourceAbsolute}" _slangContents)
            string(REGEX MATCH "numthreads\\([ \t]*([0-9]+)[ \t]*," _unused "${_slangContents}")
            set(_threadsX "${CMAKE_MATCH_1}")
            if(NOT _threadsX)
                set(_threadsX "64")
            endif()
            file(WRITE "${workgroup}" "${_threadsX}\n")
            add_custom_command(
                OUTPUT "${output}"
                COMMAND "${CMAKE_COMMAND}" -E make_directory "${ARG_OUTPUT_DIR}"
                COMMAND "${SPES_SLANGC_EXECUTABLE}" "${sourceAbsolute}" -target metal -D SPES_METAL -o "${msl}"
                COMMAND xcrun metal -sdk macosx -std=metal3.0 -o "${air}" "${msl}"
                COMMAND xcrun metallib -o "${output}" "${air}"
                DEPENDS "${sourceAbsolute}" ${extraDepends}
                COMMENT "Slang: ${stem}.slang -> ${stem}.metallib"
                VERBATIM)
            list(APPEND outputs "${workgroup}")
        else()
            set(output "${ARG_OUTPUT_DIR}/${stem}.spv")
            add_custom_command(
                OUTPUT "${output}"
                COMMAND "${CMAKE_COMMAND}" -E make_directory "${ARG_OUTPUT_DIR}"
                COMMAND "${SPES_SLANGC_EXECUTABLE}" "${sourceAbsolute}" -target spirv -profile spirv_1_5 -o "${output}"
                DEPENDS "${sourceAbsolute}" ${extraDepends}
                COMMENT "Slang: ${stem}.slang -> ${stem}.spv"
                VERBATIM)
        endif()
        list(APPEND outputs "${output}")
    endforeach()

    add_custom_target(${target} ALL DEPENDS ${outputs})
    set_target_properties(${target} PROPERTIES FOLDER "shaders")
endfunction()
