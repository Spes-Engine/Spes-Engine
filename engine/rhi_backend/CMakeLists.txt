# Header-only backend selection (Metal by default on macOS, Vulkan elsewhere).
add_library(spes_rhi_backend INTERFACE)
add_library(spes::rhi_backend ALIAS spes_rhi_backend)
target_include_directories(spes_rhi_backend INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(spes_rhi_backend INTERFACE spes::rhi_vulkan)
if(APPLE)
    target_link_libraries(spes_rhi_backend INTERFACE spes::rhi_metal)
endif()
set_target_properties(spes_rhi_backend PROPERTIES FOLDER "engine")
