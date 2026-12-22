spes_add_module(rhi
    SOURCES
        src/types.cpp
    DEPENDS
        spes::core)

spes_add_module_tests(rhi
    SOURCES
        tests/test_format.cpp
        tests/test_handle_pool.cpp
        tests/test_types.cpp)
