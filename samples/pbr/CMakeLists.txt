add_executable(spes_sample_pbr main.cpp)
target_link_libraries(spes_sample_pbr PRIVATE spes::core spes::math spes::platform spes::rhi_backend
    spes::render spes::assets)
spes_apply_test_options(spes_sample_pbr)
set_target_properties(spes_sample_pbr PROPERTIES FOLDER "samples")

# Smoke tests: open a window, render frames with a deterministic orbit camera (resizing halfway),
# present, and exit. On Linux they run inside a virtual X display when xvfb-run is available.
# Exit code 77 means "skipped" (no window system or no Vulkan device); SPES_REQUIRE_GPU=1 turns a
# missing device into a failure.
if(SPES_BUILD_TESTS)
    find_program(SPES_XVFB_RUN xvfb-run)
    if(SPES_XVFB_RUN AND NOT WIN32)
        set(SPES_PBR_TEST_RUNNER "${SPES_XVFB_RUN}" -a)
    else()
        set(SPES_PBR_TEST_RUNNER)
    endif()
    if(SPES_PBR_TEST_RUNNER OR WIN32)
        add_test(NAME spes_sample_pbr
            COMMAND ${SPES_PBR_TEST_RUNNER} "$<TARGET_FILE:spes_sample_pbr>"
                    --frames=8 --validation --meshlets=auto)
        set_tests_properties(spes_sample_pbr PROPERTIES
            SKIP_RETURN_CODE 77
            ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0;TSAN_OPTIONS=suppressions=${SPES_TSAN_SUPPRESSIONS}")

        if(TARGET spes_assetc)
            set(SPES_PBR_SMOKE_ASSETS "${CMAKE_CURRENT_BINARY_DIR}/assets")
            add_custom_command(
                OUTPUT "${SPES_PBR_SMOKE_ASSETS}/manifest.spm"
                COMMAND "${CMAKE_COMMAND}" -E make_directory "${SPES_PBR_SMOKE_ASSETS}"
                COMMAND "$<TARGET_FILE:spes_assetc>" import "${CMAKE_SOURCE_DIR}/tests/data/test_quad.gltf"
                        --root "${SPES_PBR_SMOKE_ASSETS}"
                DEPENDS spes_assetc "${CMAKE_SOURCE_DIR}/tests/data/test_quad.gltf"
                COMMENT "Import test_quad.gltf for the PBR sample smoke test"
                VERBATIM)
            add_custom_target(spes_sample_pbr_assets DEPENDS "${SPES_PBR_SMOKE_ASSETS}/manifest.spm")
            add_dependencies(spes_sample_pbr spes_sample_pbr_assets)

            add_test(NAME spes_sample_pbr_model
                COMMAND ${SPES_PBR_TEST_RUNNER} "$<TARGET_FILE:spes_sample_pbr>"
                        "--assets=${SPES_PBR_SMOKE_ASSETS}" "--model=test_quad.model"
                        "--environment=${CMAKE_SOURCE_DIR}/tests/data/test_environment.hdr"
                        --frames=8 --validation --meshlets=auto)
            set_tests_properties(spes_sample_pbr_model PROPERTIES
                SKIP_RETURN_CODE 77
                ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0;TSAN_OPTIONS=suppressions=${SPES_TSAN_SUPPRESSIONS}")
        endif()
    endif()
endif()
