# Minimal Dear ImGui editor (own RHI renderer, no ImGui Vulkan backend).
set(IMGUI_VERSION "1.92.4")
set(IMGUI_ARCHIVE_HASH "0e175d4d941112532549b418ced0bd546abe9024ecb9b5f431f8a67a2197b0ba")
include(FetchContent)
if(POLICY CMP0169)
    cmake_policy(SET CMP0169 OLD)
endif()
FetchContent_Declare(spes_imgui
    URL "https://github.com/ocornut/imgui/archive/refs/tags/v${IMGUI_VERSION}.tar.gz"
    URL_HASH SHA256=${IMGUI_ARCHIVE_HASH}
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)

FetchContent_GetProperties(spes_imgui)
if(NOT spes_imgui_POPULATED)
    FetchContent_Populate(spes_imgui)
endif()

set(IMGUI_SOURCES
    "${spes_imgui_SOURCE_DIR}/imgui.cpp"
    "${spes_imgui_SOURCE_DIR}/imgui_draw.cpp"
    "${spes_imgui_SOURCE_DIR}/imgui_tables.cpp"
    "${spes_imgui_SOURCE_DIR}/imgui_widgets.cpp")

# Dear ImGui is third-party code: compile it in its own translation units with warnings disabled so
# engine warning flags do not need patching upstream.
add_library(spes_imgui_lib STATIC ${IMGUI_SOURCES})
target_include_directories(spes_imgui_lib PUBLIC "${spes_imgui_SOURCE_DIR}")
if(MSVC)
    target_compile_options(spes_imgui_lib PRIVATE /W0)
    set_source_files_properties(${IMGUI_SOURCES} PROPERTIES COMPILE_OPTIONS "/wd4996")
else()
    target_compile_options(spes_imgui_lib PRIVATE -w)
endif()
set_target_properties(spes_imgui_lib PROPERTIES FOLDER "third_party")

if(SPES_SLANGC_EXECUTABLE)
    set(SPES_EDITOR_SHADER_DIR "${CMAKE_CURRENT_BINARY_DIR}/shaders")
    spes_compile_slang(spes_editor_shaders
        SOURCES shaders/imgui.slang
        OUTPUT_DIR "${SPES_EDITOR_SHADER_DIR}")
endif()

spes_add_module(editor
    SOURCES
        src/imgui_renderer.cpp
        src/gizmo.cpp
        src/editor.cpp
        src/editor_app.cpp
    DEPENDS
        spes::core
        spes::math
        spes::platform
        spes::rhi
        spes::rhi_backend
        spes::render
        spes::assets
        spes::scene
        spes::runtime
        spes_imgui_lib)

target_include_directories(spes_editor PUBLIC "${spes_imgui_SOURCE_DIR}")
if(SPES_SLANGC_EXECUTABLE)
    add_dependencies(spes_editor spes_editor_shaders)
    target_compile_definitions(spes_editor PRIVATE
        "SPES_EDITOR_SHADER_DIR=\"${SPES_EDITOR_SHADER_DIR}\"")
endif()

spes_add_module_tests(editor
    SOURCES
        tests/test_editor.cpp)
