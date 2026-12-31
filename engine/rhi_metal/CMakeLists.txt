# Metal backend (Apple only). Objective-C++ sources are compiled with ARC; all Objective-C types stay
# inside .mm files, so the public header remains C++ only. Metal is a system framework: no extra
# third-party dependencies (in particular, no MoltenVK).
add_library(spes_rhi_metal STATIC
    src/metal_commands.mm
    src/metal_device.mm
    src/metal_validation.cpp)
add_library(spes::rhi_metal ALIAS spes_rhi_metal)

target_include_directories(spes_rhi_metal PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(spes_rhi_metal PUBLIC
    spes::core spes::rhi
    "-framework Metal" "-framework Foundation" "-framework AppKit" "-framework QuartzCore")

set_source_files_properties(src/metal_commands.mm src/metal_device.mm PROPERTIES
    COMPILE_OPTIONS "-fobjc-arc")
set_source_files_properties(src/metal_validation.cpp PROPERTIES
    COMPILE_OPTIONS "-fno-exceptions;-fno-rtti")

target_compile_options(spes_rhi_metal PRIVATE -Wall -Wextra)
if(SPES_WARNINGS_AS_ERRORS)
    target_compile_options(spes_rhi_metal PRIVATE -Werror)
endif()
set_target_properties(spes_rhi_metal PROPERTIES FOLDER "engine")
