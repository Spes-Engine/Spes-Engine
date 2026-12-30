# SDL3 (zlib license), pinned to an exact release tarball and verified by SHA-256 hash.
# To update: download the new release tarball from
# https://github.com/libsdl-org/SDL/releases, update SDL3_VERSION, the URL, and SDL3_HASH.
# See third_party/README.md.
include(FetchContent)

set(SDL3_VERSION "3.4.22")
set(SDL3_HASH "60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427")

# Static library on desktop: no runtime DLL to deploy next to the executable or editor.
# Android's SDLActivity loads libSDL3.so through System.loadLibrary() before starting SDL_main,
# so SDL3 must be built as a shared library there.
if(ANDROID)
    set(SDL_SHARED ON CACHE BOOL "" FORCE)
    set(SDL_STATIC OFF CACHE BOOL "" FORCE)
else()
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
endif()
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
# The platform layer uses video/keyboard/mouse/timer only. Everything else stays off to keep
# SDL's build small and fast; enable subsystems here as later milestones need them (gamepad
# input needs SDL_JOYSTICK/SDL_HIDAPI; the Vulkan RHI swapchain will enable SDL_VULKAN).
set(SDL_AUDIO OFF CACHE BOOL "" FORCE)
set(SDL_CAMERA OFF CACHE BOOL "" FORCE)
set(SDL_DIALOG OFF CACHE BOOL "" FORCE)
set(SDL_GPU OFF CACHE BOOL "" FORCE)
set(SDL_HAPTIC OFF CACHE BOOL "" FORCE)
set(SDL_HIDAPI OFF CACHE BOOL "" FORCE)
set(SDL_JOYSTICK OFF CACHE BOOL "" FORCE)
set(SDL_KMSDRM OFF CACHE BOOL "" FORCE)
set(SDL_POWER OFF CACHE BOOL "" FORCE)
set(SDL_RENDER OFF CACHE BOOL "" FORCE)
set(SDL_SENSOR OFF CACHE BOOL "" FORCE)
set(SDL_TRAY OFF CACHE BOOL "" FORCE)
set(SDL_VULKAN OFF CACHE BOOL "" FORCE)

# SYSTEM: SDL headers must not be able to fail our warnings-as-errors builds.
FetchContent_Declare(SDL3 SYSTEM
    URL "https://github.com/libsdl-org/SDL/releases/download/release-${SDL3_VERSION}/SDL3-${SDL3_VERSION}.tar.gz"
    URL_HASH "SHA256=${SDL3_HASH}")
FetchContent_MakeAvailable(SDL3)

spes_add_module(platform
    SOURCES
        src/filesystem.cpp
        src/input.cpp
        src/platform.cpp
        src/timing.cpp
        src/window.cpp
    DEPENDS
        spes::core
        SDL3::SDL3)

spes_add_module_tests(platform
    SOURCES
        tests/test_android.cpp
        tests/test_filesystem.cpp
        tests/test_input.cpp
        tests/test_timing.cpp
        tests/test_window.cpp)

if(SPES_BUILD_TESTS)
    # The dummy video driver lets window/input tests run headless on every CI machine.
    set_tests_properties(spes_platform PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=dummy")
endif()
