add_subdirectory(gameplay)

add_executable(spes_editor_exe main.cpp)
set_target_properties(spes_editor_exe PROPERTIES OUTPUT_NAME "spes_editor" FOLDER "samples")
target_include_directories(spes_editor_exe PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../common")
target_link_libraries(spes_editor_exe PRIVATE spes::editor spes::platform spes::core)
target_compile_definitions(spes_editor_exe PRIVATE
    "SPES_EDITOR_GAMEPLAY_PATH=\"$<TARGET_FILE:spes_gameplay>\"")
spes_apply_test_options(spes_editor_exe)
add_dependencies(spes_editor_exe spes_gameplay)

if(SPES_BUILD_TESTS)
    # A deterministic scene file used by the smoke test; saved in the exact format of scene::saveScene.
    set(SPES_EDITOR_SMOKE_SCENE "${CMAKE_CURRENT_BINARY_DIR}/smoke_scene.txt")
    file(WRITE "${SPES_EDITOR_SMOKE_SCENE}"
        "spes_scene 1\n"
        "component 0 Name 1\n"
        "component 1 Transform 1\n"
        "component 2 MeshRenderer 1\n"
        "component 3 DirectionalLight 1\n"
        "entity 0 1\n"
        "  Name Ground\n"
        "  Transform 0 -0.5 0 0 0 0 1 1 1 1\n"
        "  MeshRenderer 2 0\n"
        "entity 1 1\n"
        "  Name Cube\n"
        "  Transform -1.25 0.5 0 0 0 0 1 1 1 1\n"
        "  MeshRenderer 0 0\n"
        "entity 2 1\n"
        "  Name Sphere\n"
        "  Transform 1.25 0.5 0 0 0 0 1 1 1 1\n"
        "  MeshRenderer 1 0\n"
        "entity 3 1\n"
        "  Name Sun\n"
        "  DirectionalLight 0.45 0.72 0.52 1 0.96 0.9 2.5\n")

    find_program(SPES_XVFB_RUN xvfb-run)
    if(SPES_XVFB_RUN AND NOT WIN32)
        set(SPES_EDITOR_TEST_RUNNER "${SPES_XVFB_RUN}" -a)
    else()
        set(SPES_EDITOR_TEST_RUNNER)
    endif()
    if(SPES_EDITOR_TEST_RUNNER OR WIN32)
        add_test(NAME spes_editor
            COMMAND ${SPES_EDITOR_TEST_RUNNER} "$<TARGET_FILE:spes_editor_exe>"
                    "--scene=${SPES_EDITOR_SMOKE_SCENE}" "--gameplay=$<TARGET_FILE:spes_gameplay>"
                    --frames=8 --validation)
        set_tests_properties(spes_editor PROPERTIES
            SKIP_RETURN_CODE 77
            ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0;TSAN_OPTIONS=suppressions=${SPES_TSAN_SUPPRESSIONS}")
    endif()
endif()
