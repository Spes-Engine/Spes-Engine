add_executable(spes_shaderc
    src/main.cpp
)

target_link_libraries(spes_shaderc PRIVATE spes::core spes::shader)
spes_apply_engine_options(spes_shaderc)
set_target_properties(spes_shaderc PROPERTIES FOLDER "tools")

# Smoke test: compile a shader through the command-line tool and write its reflection.
if(SPES_BUILD_TESTS AND SPES_SLANGC_EXECUTABLE)
    add_test(NAME spes_shaderc
        COMMAND spes_shaderc
            --source "${CMAKE_SOURCE_DIR}/samples/triangle/shaders/triangle.slang"
            --entry vsMain --stage vertex
            --slangc "${SPES_SLANGC_EXECUTABLE}"
            -o "${CMAKE_CURRENT_BINARY_DIR}/smoke/triangle_vs.spv"
            --reflection "${CMAKE_CURRENT_BINARY_DIR}/smoke/triangle_vs.json")
endif()
