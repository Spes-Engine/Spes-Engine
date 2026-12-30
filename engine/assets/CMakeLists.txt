spes_add_module(assets
    SOURCES
        src/asset_database.cpp
        src/asset_format.cpp
        src/cgltf_impl.cpp
        src/gltf_importer.cpp
        src/hdr_image.cpp
        src/meshlet_generator.cpp
        src/stb_image_impl.cpp
    DEPENDS
        spes::core
        spes::math
        spes::platform)

target_include_directories(spes_assets PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party)

if(MSVC)
    set_source_files_properties(src/cgltf_impl.cpp src/stb_image_impl.cpp PROPERTIES COMPILE_OPTIONS "/w")
else()
    set_source_files_properties(src/cgltf_impl.cpp src/stb_image_impl.cpp PROPERTIES COMPILE_OPTIONS "-w")
endif()

spes_add_module_tests(assets
    SOURCES
        tests/test_assets.cpp
        tests/test_gltf_importer.cpp)

if(TARGET spes_assets_tests)
    target_compile_definitions(spes_assets_tests PRIVATE
        "SPES_TEST_DATA_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/../../tests/data\"")
endif()
