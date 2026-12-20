add_executable(spes_shaderc
    src/main.cpp
)

target_link_libraries(spes_shaderc PRIVATE spes::core spes::shader)
spes_apply_engine_options(spes_shaderc)
set_target_properties(spes_shaderc PROPERTIES FOLDER "tools")
