find_package(Threads REQUIRED)

configure_file(
    include/spes/core/version.h.in
    "${CMAKE_CURRENT_BINARY_DIR}/generated/spes/core/version.h"
    @ONLY)

spes_add_module(core
    SOURCES
        src/assert.cpp
        src/content_id.cpp
        src/job_system.cpp
        src/log.cpp
        src/memory.cpp
        src/result.cpp
        src/string_util.cpp
    DEPENDS
        Threads::Threads)

target_include_directories(spes_core PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/generated>)

# Assertions are on in Debug builds, or in any build with -DSPES_FORCE_ASSERTS=ON.
target_compile_definitions(spes_core PUBLIC
    $<$<OR:$<CONFIG:Debug>,$<BOOL:${SPES_FORCE_ASSERTS}>>:SPES_ENABLE_ASSERTS=1>)

spes_add_module_tests(core
    SOURCES
        tests/test_assert.cpp
        tests/test_content_id.cpp
        tests/test_hash.cpp
        tests/test_job_system.cpp
        tests/test_log.cpp
        tests/test_memory.cpp
        tests/test_result.cpp
        tests/test_string_util.cpp
        tests/test_types.cpp
        tests/test_version.cpp)
