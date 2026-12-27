# Samples are small programs that exercise the engine. They are built by default and double as
# end-to-end tests (see the smoke test registered below).
option(SPES_BUILD_SAMPLES "Build the sample programs" ON)

if(SPES_BUILD_SAMPLES)
    if(SPES_SLANGC_EXECUTABLE)
        add_subdirectory(triangle)
        add_subdirectory(cube)
        add_subdirectory(model)
        add_subdirectory(pbr)
        add_subdirectory(editor)
    else()
        message(STATUS "Samples need the Slang shader compiler; skipping them (see third_party/README.md).")
    endif()
endif()
