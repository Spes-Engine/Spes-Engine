if(SPES_SLANGC_EXECUTABLE)
    set(SPES_RENDER_SHADER_DIR "${CMAKE_CURRENT_BINARY_DIR}/shaders" CACHE INTERNAL "Compiled render SPIR-V directory")
    spes_compile_slang(spes_render_shaders
        SOURCES shaders/bloom.slang shaders/cull.slang shaders/cull_meshlets.slang shaders/fxaa.slang
                shaders/ibl.slang shaders/meshlet_mesh.slang shaders/meshlet_task.slang
                shaders/pbr.slang shaders/shadows.slang shaders/skybox.slang shaders/tonemap.slang
        OUTPUT_DIR "${SPES_RENDER_SHADER_DIR}")
endif()

spes_add_module(render
    SOURCES
        src/bloom.cpp
        src/camera.cpp
        src/checkerboard.cpp
        src/frustum_culling.cpp
        src/fxaa.cpp
        src/gpu_instances.cpp
        src/ibl.cpp
        src/mesh.cpp
        src/model_loader.cpp
        src/pbr_renderer.cpp
        src/pbr_types.cpp
        src/render_graph.cpp
        src/shadows.cpp
        src/upload.cpp
        src/vertex.cpp
    DEPENDS
        spes::core
        spes::math
        spes::rhi
        spes::assets)

if(SPES_SLANGC_EXECUTABLE)
    add_dependencies(spes_render spes_render_shaders)
    target_compile_definitions(spes_render PUBLIC
        "SPES_RENDER_SHADER_DIR=\"${SPES_RENDER_SHADER_DIR}\"")
endif()

spes_add_module_tests(render
    SOURCES
        tests/test_arena_function.cpp
        tests/test_camera.cpp
        tests/test_frustum_culling.cpp
        tests/test_mesh.cpp
        tests/test_pbr_types.cpp
        tests/test_render_graph.cpp
        tests/test_shadows_bloom.cpp)
