# Vulkan dependencies are vendored in third_party/ (see third_party/README.md): the C headers, volk
# (loads Vulkan at runtime, so no link-time dependency on a Vulkan SDK) and VMA (memory allocation).
enable_language(C)

set(SPES_THIRD_PARTY_DIR "${CMAKE_SOURCE_DIR}/third_party")

add_library(spes_vulkan_headers INTERFACE)
target_include_directories(spes_vulkan_headers SYSTEM INTERFACE "${SPES_THIRD_PARTY_DIR}/vulkan-headers/include")
target_compile_definitions(spes_vulkan_headers INTERFACE VK_NO_PROTOTYPES)

# Window-system surface support (swapchains). The matching platform headers (X11, Wayland, Windows) are
# only ever included by src/vulkan_surface.cpp, because they define macros that clash with RHI names.
if(WIN32)
    set(SPES_VULKAN_PLATFORM_DEFINES VK_USE_PLATFORM_WIN32_KHR NOMINMAX WIN32_LEAN_AND_MEAN)
elseif(UNIX AND NOT APPLE AND NOT ANDROID)
    set(SPES_VULKAN_PLATFORM_DEFINES VK_USE_PLATFORM_XLIB_KHR VK_USE_PLATFORM_WAYLAND_KHR)
else()
    set(SPES_VULKAN_PLATFORM_DEFINES "")
endif()

add_library(spes_volk STATIC "${SPES_THIRD_PARTY_DIR}/volk/volk.c")
target_compile_definitions(spes_volk PRIVATE ${SPES_VULKAN_PLATFORM_DEFINES})
target_include_directories(spes_volk SYSTEM PUBLIC "${SPES_THIRD_PARTY_DIR}/volk")
target_link_libraries(spes_volk PUBLIC spes_vulkan_headers ${CMAKE_DL_LIBS})

add_library(spes_vma STATIC "${SPES_THIRD_PARTY_DIR}/vma/vma_impl.cpp")
target_include_directories(spes_vma SYSTEM PUBLIC "${SPES_THIRD_PARTY_DIR}/vma")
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
    set_tests_properties(spes_rhi_vulkan PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
endif()
