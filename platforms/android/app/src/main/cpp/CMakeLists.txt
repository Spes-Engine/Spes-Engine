# External native build entry point used by platforms/android/app/build.gradle.
# Gradle passes -DSPES_ROOT_DIR=<repo root> and -DSPES_ANDROID_ASSETS_DIR=<app/src/main/assets>.
cmake_minimum_required(VERSION 3.25)

project(SpesAndroidCube LANGUAGES CXX C)

if(NOT SPES_ROOT_DIR OR NOT EXISTS "${SPES_ROOT_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "SPES_ROOT_DIR must point at the Spes Engine repository root")
endif()

add_subdirectory("${SPES_ROOT_DIR}" "${CMAKE_BINARY_DIR}/spes")
