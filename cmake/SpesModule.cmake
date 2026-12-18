# spes_add_module(<name>
#     SOURCES <files...>
#     DEPENDS <targets...>)
#
# Creates the static library spes_<name> (alias spes::<name>).
# Public headers live in <module>/include/spes/<name>/, private code in <module>/src/.
function(spes_add_module name)
    cmake_parse_arguments(ARG "" "" "SOURCES;DEPENDS" ${ARGN})

    add_library(spes_${name} STATIC ${ARG_SOURCES})
    add_library(spes::${name} ALIAS spes_${name})

    target_include_directories(spes_${name} PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
    target_link_libraries(spes_${name} PUBLIC ${ARG_DEPENDS})

    spes_apply_engine_options(spes_${name})
    set_target_properties(spes_${name} PROPERTIES FOLDER "engine")
endfunction()

# spes_add_module_tests(<name>
#     SOURCES <files...>
#     DEPENDS <targets...>)
#
# Creates the test executable spes_<name>_tests and registers it with CTest.
function(spes_add_module_tests name)
    if(NOT SPES_BUILD_TESTS)
        return()
    endif()
    cmake_parse_arguments(ARG "" "" "SOURCES;DEPENDS" ${ARGN})

    add_executable(spes_${name}_tests ${ARG_SOURCES})
    target_link_libraries(spes_${name}_tests PRIVATE spes::${name} spes_test_support ${ARG_DEPENDS})
    spes_apply_test_options(spes_${name}_tests)
    set_target_properties(spes_${name}_tests PROPERTIES FOLDER "tests")
    add_test(NAME spes_${name} COMMAND spes_${name}_tests)
endfunction()
