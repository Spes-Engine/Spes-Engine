# Vulkan backend. Fetches Vulkan-Headers and volk (MIT) at exact pinned versions.
# The system Vulkan loader is not linked directly; volk loads it at runtime.
include(FetchContent)

set(VULKAN_HEADERS_VERSION "vulkan-sdk-1.4.370.0")
set(VULKAN_HEADERS_HASH "e5c30210ffe513138552c12f5e3cc98224c9982df6ed93a4b7c76e7a8524ac1e")
set(VOLK_VERSION "1.4.350")
set(VOLK_HASH "e47c6efe5294bb03729a976b385864bba5daf46ec60f0bdea11e1d1446345f9a")

FetchContent_Declare(VulkanHeaders SYSTEM
    URL "https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/${VULKAN_HEADERS_VERSION}.tar.gz"
    URL_HASH "SHA256=${VULKAN_HEADERS_HASH}")
FetchContent_MakeAvailable(VulkanHeaders)

set(VOLK_PULL_IN_VULKAN OFF CACHE BOOL "" FORCE)
set(VOLK_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(volk SYSTEM
    URL "https://github.com/zeux/volk/archive/refs/tags/${VOLK_VERSION}.tar.gz"
    URL_HASH "SHA256=${VOLK_HASH}")
FetchContent_MakeAvailable(volk)

# volk needs the Vulkan headers but we do not link the loader.
target_link_libraries(volk PUBLIC Vulkan::Headers)

spes_add_module(rhi_vulkan
    SOURCES
        src/vulkan_device.cpp
    DEPENDS
        spes::core
        spes::rhi
        volk_headers
        Vulkan::Headers)

# Link volk for the loader implementation (volk.c) and platform loader helpers (dlopen/LoadLibrary).
target_link_libraries(spes_rhi_vulkan PRIVATE volk)

spes_add_module_tests(rhi_vulkan
    SOURCES
        tests/test_vulkan_device.cpp)
