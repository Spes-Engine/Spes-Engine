spes_compile_slang(spes_sample_triangle_shaders
    SOURCES shaders/triangle.slang
    OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/shaders")

add_executable(spes_sample_triangle main.cpp)
target_link_libraries(spes_sample_triangle PRIVATE spes::core spes::platform spes::rhi_backend spes::render)
add_dependencies(spes_sample_triangle spes_sample_triangle_shaders)
target_compile_definitions(spes_sample_triangle PRIVATE
    "SPES_SAMPLE_SHADER_DIR=\"${CMAKE_CURRENT_BINARY_DIR}/shaders\"")
spes_apply_test_options(spes_sample_triangle)
set_target_properties(spes_sample_triangle PROPERTIES FOLDER "samples")

# Smoke test: open a window, render frames (resizing it halfway), present, and exit. On Linux it runs
# inside a virtual X display when xvfb-run is available. Exit code 77 means "skipped" (no window
# system or no Vulkan device here); SPES_REQUIRE_GPU=1 turns a missing device into a failure.
if(SPES_BUILD_TESTS)
    find_program(SPES_XVFB_RUN xvfb-run)
    if(SPES_XVFB_RUN AND NOT WIN32)
        add_test(NAME spes_sample_triangle
            COMMAND "${SPES_XVFB_RUN}" -a "$<TARGET_FILE:spes_sample_triangle>" --frames=90 --validation)
    else()
        add_test(NAME spes_sample_triangle COMMAND spes_sample_triangle --frames=90 --validation)
    endif()
    # ASAN_OPTIONS: leaks reported from the software GPU driver's threads are not ours (see engine/rhi_vulkan).
    set_tests_properties(spes_sample_triangle PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 120
        ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0;TSAN_OPTIONS=suppressions=${SPES_TSAN_SUPPRESSIONS}")
endif()
