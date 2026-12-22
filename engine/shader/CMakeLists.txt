spes_add_module(shader
    SOURCES
        src/shader_compiler.cpp
    DEPENDS
        spes::core)

spes_add_module_tests(shader
    SOURCES
        tests/test_shader_compiler.cpp)

# Tests that run a real slangc use the compiler found by cmake/SpesSlang.cmake (or the SPES_SLANGC
# environment variable at runtime). Without one those cases skip themselves.
if(TARGET spes_shader_tests AND SPES_SLANGC_EXECUTABLE)
    target_compile_definitions(spes_shader_tests PRIVATE "SPES_TEST_SLANGC=\"${SPES_SLANGC_EXECUTABLE}\"")
endif()
