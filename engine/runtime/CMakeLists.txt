spes_add_module(runtime
    SOURCES
        src/dynamic_library.cpp
        src/gameplay_host.cpp
        src/gameplay_module.cpp
    DEPENDS
        spes::core
        spes::math
        spes::platform
        spes::scene)

if(SPES_BUILD_TESTS)
    # Tiny C-ABI gameplay libraries used to verify reload behavior. Each is compiled with a different
    # constant (and one with a mismatched ABI version); none depends on engine C++ runtime symbols.
    set(spes_test_gameplay_a 1.0 SPES_GAMEPLAY_ABI_VERSION)
    set(spes_test_gameplay_b 2.0 SPES_GAMEPLAY_ABI_VERSION)
    set(spes_test_gameplay_bad_abi 1.0 99u)
    foreach(name IN ITEMS a b bad_abi)
        list(GET spes_test_gameplay_${name} 0 delta)
        list(GET spes_test_gameplay_${name} 1 abi)
        set(target "spes_test_gameplay_${name}")
        add_library(${target} SHARED tests/gameplay_test_lib.cpp)
        target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
        target_compile_definitions(${target} PRIVATE
            "SPES_TEST_GAMEPLAY_DELTA=${delta}f"
            "SPES_TEST_GAMEPLAY_ABI=${abi}")
        if(MSVC)
            target_compile_options(${target} PRIVATE /W4 /permissive- /Zc:__cplusplus /GR-)
            if(SPES_WARNINGS_AS_ERRORS)
                target_compile_options(${target} PRIVATE /WX)
            endif()
        else()
            target_compile_options(${target} PRIVATE
                -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
                -fno-exceptions -fno-rtti)
            if(SPES_WARNINGS_AS_ERRORS)
                target_compile_options(${target} PRIVATE -Werror)
            endif()
        endif()
        set_target_properties(${target} PROPERTIES FOLDER "tests")
    endforeach()

    spes_add_module_tests(runtime
        SOURCES
            tests/test_hot_reload.cpp
        DEPENDS
            spes::scene)
    target_compile_definitions(spes_runtime_tests PRIVATE
        "SPES_TEST_GAMEPLAY_A_PATH=\"$<TARGET_FILE:spes_test_gameplay_a>\""
        "SPES_TEST_GAMEPLAY_B_PATH=\"$<TARGET_FILE:spes_test_gameplay_b>\""
        "SPES_TEST_GAMEPLAY_BAD_ABI_PATH=\"$<TARGET_FILE:spes_test_gameplay_bad_abi>\"")
    add_dependencies(spes_runtime_tests
        spes_test_gameplay_a spes_test_gameplay_b spes_test_gameplay_bad_abi)
endif()
