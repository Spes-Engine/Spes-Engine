spes_add_module(math
    SOURCES
        src/mat.cpp
        src/quat.cpp
    DEPENDS
        spes::core)

spes_add_module_tests(math
    SOURCES
        tests/test_scalar.cpp
        tests/test_vec.cpp
        tests/test_mat.cpp
        tests/test_quat.cpp)
