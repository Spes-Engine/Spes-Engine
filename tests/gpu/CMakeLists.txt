# GPU integration tests: they need a Vulkan device and combine several engine modules, so they live
# here instead of in a module's own tests/ directory (see CONTRIBUTING.md for module layering). They
# skip themselves without a device unless SPES_REQUIRE_GPU=1.
set(SPES_GPU_TEST_SHADER_DIR "${CMAKE_CURRENT_BINARY_DIR}/shaders")

add_executable(spes_gpu_tests
    test_compute_culling_gpu.cpp
    test_meshlets_gpu.cpp
    test_pbr_gpu.cpp
    test_render_graph_gpu.cpp
    test_textured_mesh_gpu.cpp
    test_model_gpu.cpp
    test_shadows_bloom_fxaa_gpu.cpp)
target_link_libraries(spes_gpu_tests PRIVATE spes::core spes::math spes::render spes::rhi_backend
    spes::assets spes::platform spes_test_support)
spes_apply_test_options(spes_gpu_tests)
set_target_properties(spes_gpu_tests PROPERTIES FOLDER "tests")
target_compile_definitions(spes_gpu_tests PRIVATE
    "SPES_TEST_DATA_DIR=\"${CMAKE_SOURCE_DIR}/tests/data\"")

if(SPES_SLANGC_EXECUTABLE)
    spes_compile_slang(spes_gpu_test_shaders
        SOURCES shaders/compute_roundtrip.slang shaders/write_indirect.slang shaders/triangle.slang
                shaders/mip.slang shaders/cube_sample.slang
                "${CMAKE_SOURCE_DIR}/samples/cube/shaders/mesh.slang"
        OUTPUT_DIR "${SPES_GPU_TEST_SHADER_DIR}")
    add_dependencies(spes_gpu_tests spes_gpu_test_shaders)
    target_compile_definitions(spes_gpu_tests PRIVATE
        SPES_HAVE_TEST_SHADERS=1
        "SPES_GPU_TEST_SHADER_DIR=\"${SPES_GPU_TEST_SHADER_DIR}\"")
else()
    target_compile_definitions(spes_gpu_tests PRIVATE SPES_HAVE_TEST_SHADERS=0)
endif()
if(TARGET spes_render_shaders)
    add_dependencies(spes_gpu_tests spes_render_shaders)
    target_compile_definitions(spes_gpu_tests PRIVATE SPES_HAVE_RENDER_SHADERS=1)
endif()

add_test(NAME spes_gpu COMMAND spes_gpu_tests)
# Leaks reported from the software GPU driver's threads are not ours (see engine/rhi_vulkan).
set_tests_properties(spes_gpu PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0;TSAN_OPTIONS=suppressions=${SPES_TSAN_SUPPRESSIONS}")
