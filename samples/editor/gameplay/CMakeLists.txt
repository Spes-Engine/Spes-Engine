# Gameplay shared library loaded by spes_editor through the C ABI (see docs/hot-reload.md).
# Edit kDefaultSpinSpeed in spinner.cpp, rebuild this target, and the running editor picks up the
# change within 0.5 s without restarting (host-owned component state survives).
add_library(spes_gameplay SHARED spinner.cpp)
target_include_directories(spes_gameplay PRIVATE "${CMAKE_SOURCE_DIR}/engine/runtime/include")
if(MSVC)
    target_compile_options(spes_gameplay PRIVATE /W4 /permissive- /Zc:__cplusplus /GR-)
    if(SPES_WARNINGS_AS_ERRORS)
        target_compile_options(spes_gameplay PRIVATE /WX)
    endif()
else()
    target_compile_options(spes_gameplay PRIVATE
        -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
        -fno-exceptions -fno-rtti)
    if(SPES_WARNINGS_AS_ERRORS)
        target_compile_options(spes_gameplay PRIVATE -Werror)
    endif()
endif()
set_target_properties(spes_gameplay PROPERTIES FOLDER "samples")
