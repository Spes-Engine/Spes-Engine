spes_add_module(shader
    SOURCES
        src/shader_compiler.cpp
    DEPENDS
        spes::core)

spes_add_module_tests(shader
    SOURCES
        tests/test_shader_compiler.cpp)

# Make the slangc path available to tests at compile time when provided.
# Tests also respect the SPES_SLANGC environment variable at runtime.
set(SPES_SLANGC "" CACHE FILEPATH "Path to slangc (optional). If empty, tests use SPES_SLANGC env or skip real Slang compile cases.")
if(SPES_SLANGC AND NOT "${SPES_SLANGC}" STREQUAL "")
    target_compile_definitions(spes_shader_tests PRIVATE SPES_TEST_SLANGC="${SPES_SLANGC}")
endif()
