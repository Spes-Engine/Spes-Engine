spes_add_module(render
    SOURCES
        src/render_graph.cpp
    DEPENDS
        spes::core
        spes::math
        spes::rhi)

spes_add_module_tests(render
    SOURCES
        tests/test_arena_function.cpp
        tests/test_render_graph.cpp)
