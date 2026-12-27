spes_add_module(scene
    SOURCES
        src/entity.cpp
        src/scene_file.cpp
        src/world.cpp
    DEPENDS
        spes::core
        spes::math
        spes::platform)

spes_add_module_tests(scene
    SOURCES
        tests/test_scene.cpp)
