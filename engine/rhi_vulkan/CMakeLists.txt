# Vulkan dependencies are fetched at configure time at exact pinned versions (see
# third_party/README.md): Vulkan-Headers, volk (loads the Vulkan loader at runtime, so no SDK is
# needed to build) and VMA (memory allocation). Only the header implementation wrapper is ours.
enable_language(C)
include(FetchContent)
if(POLICY CMP0169)
    cmake_policy(SET CMP0169 OLD)
endif()

set(SPES_VULKAN_HEADERS_VERSION "vulkan-sdk-1.4.370.0")
set(SPES_VULKAN_HEADERS_HASH "e5c30210ffe513138552c12f5e3cc98224c9982df6ed93a4b7c76e7a8524ac1e")
set(SPES_VOLK_VERSION "1.4.350")
set(SPES_VOLK_HASH "e47c6efe5294bb03729a976b385864bba5daf46ec60f0bdea11e1d1446345f9a")
set(SPES_VMA_VERSION "v3.5.0")
set(SPES_VMA_HASH "c5f3db848fca9cb9726b41f256cc3007773321fa92a86d1e0902e66474e8a9e3")

FetchContent_Declare(SpesVulkanHeaders
    URL "https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/${SPES_VULKAN_HEADERS_VERSION}.tar.gz"
    URL_HASH "SHA256=${SPES_VULKAN_HEADERS_HASH}")
FetchContent_Declare(SpesVolk
    URL "https://github.com/zeux/volk/archive/refs/tags/${SPES_VOLK_VERSION}.tar.gz"
    URL_HASH "SHA256=${SPES_VOLK_HASH}")
FetchContent_Declare(SpesVma
    URL "https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator/archive/refs/tags/${SPES_VMA_VERSION}.tar.gz"
    URL_HASH "SHA256=${SPES_VMA_HASH}")

foreach(dependency SpesVulkanHeaders SpesVolk SpesVma)
    string(TOLOWER "${dependency}" lowerName)
    FetchContent_GetProperties(${dependency})
    if(NOT ${lowerName}_POPULATED)
        FetchContent_Populate(${dependency})
    endif()
endforeach()

add_library(spes_vulkan_headers INTERFACE)
target_include_directories(spes_vulkan_headers SYSTEM INTERFACE "${spesvulkanheaders_SOURCE_DIR}/include")
target_compile_definitions(spes_vulkan_headers INTERFACE VK_NO_PROTOTYPES)

# Window-system surface support (swapchains). The matching platform headers (X11, Wayland, Windows,
# Android) are only ever included by src/vulkan_surface.cpp, because they define macros that clash
# with RHI names.
if(WIN32)
    set(SPES_VULKAN_PLATFORM_DEFINES VK_USE_PLATFORM_WIN32_KHR NOMINMAX WIN32_LEAN_AND_MEAN)
elseif(ANDROID)
    set(SPES_VULKAN_PLATFORM_DEFINES VK_USE_PLATFORM_ANDROID_KHR)
elseif(UNIX AND NOT APPLE)
    set(SPES_VULKAN_PLATFORM_DEFINES VK_USE_PLATFORM_XLIB_KHR VK_USE_PLATFORM_WAYLAND_KHR)
else()
    set(SPES_VULKAN_PLATFORM_DEFINES "")
endif()

add_library(spes_volk STATIC "${spesvolk_SOURCE_DIR}/volk.c")
target_compile_definitions(spes_volk PRIVATE ${SPES_VULKAN_PLATFORM_DEFINES})
target_include_directories(spes_volk SYSTEM PUBLIC "${spesvolk_SOURCE_DIR}")
target_link_libraries(spes_volk PUBLIC spes_vulkan_headers ${CMAKE_DL_LIBS})

add_library(spes_vma STATIC src/vma_impl.cpp)
target_include_directories(spes_vma SYSTEM PUBLIC "${spesvma_SOURCE_DIR}/include")
# VMA gets its Vulkan function pointers from the two getters we pass it (volk loads them).
target_compile_definitions(spes_vma PUBLIC VMA_STATIC_VULKAN_FUNCTIONS=0 VMA_DYNAMIC_VULKAN_FUNCTIONS=1)
target_link_libraries(spes_vma PUBLIC spes_volk)

foreach(target spes_volk spes_vma)
    if(MSVC)
        target_compile_options(${target} PRIVATE /w)
    else()
        target_compile_options(${target} PRIVATE -w)
    endif()
    set_target_properties(${target} PROPERTIES FOLDER "third_party")
endforeach()

spes_add_module(rhi_vulkan
    SOURCES
        src/vulkan_commands.cpp
        src/vulkan_device.cpp
        src/vulkan_surface.cpp
        src/vulkan_swapchain.cpp
    DEPENDS
        spes::rhi
        spes_vma)

set_source_files_properties(src/vulkan_surface.cpp PROPERTIES COMPILE_DEFINITIONS "${SPES_VULKAN_PLATFORM_DEFINES}")

# Test shaders are compiled to SPIR-V with Slang at build time.
set(SPES_TEST_SHADER_DIR "${CMAKE_CURRENT_BINARY_DIR}/shaders")
if(SPES_SLANGC_EXECUTABLE)
    spes_compile_slang(spes_rhi_vulkan_test_shaders
        SOURCES tests/shaders/triangle.slang
        OUTPUT_DIR "${SPES_TEST_SHADER_DIR}")
endif()

spes_add_module_tests(rhi_vulkan
    SOURCES
        tests/test_vulkan_device.cpp)

if(TARGET spes_rhi_vulkan_tests)
    if(SPES_SLANGC_EXECUTABLE)
        add_dependencies(spes_rhi_vulkan_tests spes_rhi_vulkan_test_shaders)
        target_compile_definitions(spes_rhi_vulkan_tests PRIVATE
            SPES_HAVE_TEST_SHADERS=1
            "SPES_TEST_SHADER_DIR=\"${SPES_TEST_SHADER_DIR}\"")
    else()
        target_compile_definitions(spes_rhi_vulkan_tests PRIVATE SPES_HAVE_TEST_SHADERS=0)
    endif()
endif()

if(TARGET spes_rhi_vulkan_tests)
    # The software Vulkan driver used on machines without a GPU starts worker threads whose
    # allocations LeakSanitizer reports at exit (they come from the unsymbolized driver, not from
    # Spes). Leak detection stays on for every other module's tests.
    set_tests_properties(spes_rhi_vulkan PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0;TSAN_OPTIONS=suppressions=${SPES_TSAN_SUPPRESSIONS}")
endif()
