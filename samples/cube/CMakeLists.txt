spes_compile_slang(spes_sample_cube_shaders
    SOURCES shaders/mesh.slang shaders/mesh_instanced.slang
    OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/shaders")

if(ANDROID)
    # The Gradle project builds this shared library and packages the compiled SPIR-V shaders
    # into the APK assets directory before merging assets.
    add_library(spes_cube SHARED main.cpp)
    target_link_libraries(spes_cube PRIVATE
        spes::core spes::math spes::platform spes::rhi_backend spes::render)
    add_dependencies(spes_cube spes_sample_cube_shaders spes_render_shaders)
    spes_apply_engine_options(spes_cube)
    set_target_properties(spes_cube PROPERTIES FOLDER "samples")

    if(SPES_ANDROID_ASSETS_DIR)
        add_custom_command(TARGET spes_cube POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${SPES_ANDROID_ASSETS_DIR}/shaders"
            COMMAND "${CMAKE_COMMAND}" -E copy
                "${CMAKE_CURRENT_BINARY_DIR}/shaders/mesh_instanced.spv"
                "${SPES_ANDROID_ASSETS_DIR}/shaders/mesh_instanced.spv"
            COMMAND "${CMAKE_COMMAND}" -E copy
                "${SPES_RENDER_SHADER_DIR}/cull.spv"
                "${SPES_ANDROID_ASSETS_DIR}/shaders/cull.spv"
            COMMENT "Packaging cube sample shaders into Android assets"
            VERBATIM)
    endif()
    return()
endif()

add_executable(spes_sample_cube main.cpp)
target_link_libraries(spes_sample_cube PRIVATE spes::core spes::math spes::platform spes::rhi_backend spes::render)
add_dependencies(spes_sample_cube spes_sample_cube_shaders)
target_compile_definitions(spes_sample_cube PRIVATE
    "SPES_SAMPLE_SHADER_DIR=\"${CMAKE_CURRENT_BINARY_DIR}/shaders\"")
spes_apply_test_options(spes_sample_cube)
set_target_properties(spes_sample_cube PROPERTIES FOLDER "samples")

# Smoke test: open a window, render frames with a deterministic orbiting camera (resizing halfway),
# present, and exit. On Linux it runs inside a virtual X display when xvfb-run is available. Exit code
# 77 means "skipped" (no window system or no Vulkan device here); SPES_REQUIRE_GPU=1 turns a missing
# device into a failure.
if(SPES_BUILD_TESTS)
    find_program(SPES_XVFB_RUN xvfb-run)
    if(SPES_XVFB_RUN AND NOT WIN32)
        add_test(NAME spes_sample_cube
            COMMAND "${SPES_XVFB_RUN}" -a "$<TARGET_FILE:spes_sample_cube>" --frames=8 --validation)
    elseif(WIN32)
        add_test(NAME spes_sample_cube COMMAND spes_sample_cube --frames=8 --validation)
    endif()
    if(TEST spes_sample_cube)
        set_tests_properties(spes_sample_cube PROPERTIES
            SKIP_RETURN_CODE 77
            ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0;TSAN_OPTIONS=suppressions=${SPES_TSAN_SUPPRESSIONS}")
    endif()
endif()
