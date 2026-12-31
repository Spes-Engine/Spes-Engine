spes_compile_slang(spes_sample_model_shaders
    SOURCES shaders/mesh.slang
    OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/shaders")

add_executable(spes_sample_model main.cpp)
target_link_libraries(spes_sample_model PRIVATE spes::core spes::math spes::platform spes::rhi_backend
    spes::render spes::assets)
add_dependencies(spes_sample_model spes_sample_model_shaders)
target_compile_definitions(spes_sample_model PRIVATE
    "SPES_SAMPLE_SHADER_DIR=\"${CMAKE_CURRENT_BINARY_DIR}/shaders\"")
spes_apply_test_options(spes_sample_model)
set_target_properties(spes_sample_model PROPERTIES FOLDER "samples")

# Smoke test: import the tiny glTF fixture with assetc at build time, then open a window, render
# frames with a deterministic orbit camera (resizing halfway), present, and exit. On Linux it runs
# inside a virtual X display when xvfb-run is available. Exit code 77 means "skipped" (no window
# system or no Vulkan device here); SPES_REQUIRE_GPU=1 turns a missing device into a failure.
if(SPES_BUILD_TESTS AND TARGET spes_assetc)
    set(SPES_MODEL_SMOKE_ASSETS "${CMAKE_CURRENT_BINARY_DIR}/assets")
    add_custom_command(
        OUTPUT "${SPES_MODEL_SMOKE_ASSETS}/manifest.spm"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${SPES_MODEL_SMOKE_ASSETS}"
        COMMAND "$<TARGET_FILE:spes_assetc>" import "${CMAKE_SOURCE_DIR}/tests/data/test_quad.gltf"
                --root "${SPES_MODEL_SMOKE_ASSETS}"
        DEPENDS spes_assetc "${CMAKE_SOURCE_DIR}/tests/data/test_quad.gltf"
        COMMENT "Import test_quad.gltf for the model sample smoke test"
        VERBATIM)
    add_custom_target(spes_sample_model_assets DEPENDS "${SPES_MODEL_SMOKE_ASSETS}/manifest.spm")
    add_dependencies(spes_sample_model spes_sample_model_assets)

    find_program(SPES_XVFB_RUN xvfb-run)
    if(SPES_XVFB_RUN AND NOT WIN32)
        add_test(NAME spes_sample_model
            COMMAND "${SPES_XVFB_RUN}" -a "$<TARGET_FILE:spes_sample_model>"
                    "--assets=${SPES_MODEL_SMOKE_ASSETS}" "--model=test_quad.model" --frames=8 --validation)
    elseif(WIN32)
        add_test(NAME spes_sample_model COMMAND spes_sample_model
                    "--assets=${SPES_MODEL_SMOKE_ASSETS}" "--model=test_quad.model" --frames=8 --validation)
    endif()
    if(TEST spes_sample_model)
        set_tests_properties(spes_sample_model PROPERTIES
            SKIP_RETURN_CODE 77
            ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0;TSAN_OPTIONS=suppressions=${SPES_TSAN_SUPPRESSIONS}")
    endif()
endif()
