# Shared unit-test support: vendored doctest plus a main().
add_library(spes_test_support STATIC test_main.cpp)
target_include_directories(spes_test_support SYSTEM PUBLIC
    "${CMAKE_SOURCE_DIR}/third_party/doctest")
set_target_properties(spes_test_support PROPERTIES FOLDER "tests")
