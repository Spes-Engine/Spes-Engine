spes_compile_slang(spes_sample_cube_shaders
    SOURCES shaders/mesh.slang shaders/mesh_instanced.slang
    OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/shaders")

add_executable(spes_sample_cube main.cpp)
target_link_libraries(spes_sample_cube PRIVATE spes::core spes::math spes::platform spes::rhi_vulkan spes::render)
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
