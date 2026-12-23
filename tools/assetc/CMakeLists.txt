add_executable(spes_assetc src/main.cpp)
target_link_libraries(spes_assetc PRIVATE spes::core spes::math spes::platform spes::assets)
spes_apply_test_options(spes_assetc)
set_target_properties(spes_assetc PROPERTIES FOLDER "tools")
