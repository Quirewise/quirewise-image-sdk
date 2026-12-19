cmake_minimum_required(VERSION 3.21)
project(QuirewiseImageSdk VERSION 0.2.0 LANGUAGES C CXX)

# Quirewise Image SDK - standalone product repository.
#
# The native C11 library is built here (static or shared, see
# QUIREWISE_IMAGE_SDK_BUILD_SHARED).  The Dart FFI package under
# bindings/dart and its examples have their own pubspec files and are not
# built by CMake.  Dependencies come from installed CMake packages:
# QuirewiseImage, QuirewisePixel and QuirewiseIr (previously installed
# Quirewise libraries and the workspace IR library).  No PDF, PDF SDK or CLI
# target is referenced or linked.

include(GNUInstallDirs)
include(CTest)
include(CMakePackageConfigHelpers)

option(QUIREWISE_IMAGE_SDK_BUILD_SHARED
    "Build quirewise_image_sdk as a shared library (OFF = static)" OFF)
option(QUIREWISE_IMAGE_SDK_BUILD_TESTS "Build the native C test suite" ON)
option(QUIREWISE_IMAGE_SDK_BUILD_EXAMPLES "Build the native C example" ON)
option(QUIREWISE_IMAGE_SDK_WERROR "Treat native SDK warnings as errors" OFF)

if(QUIREWISE_IMAGE_SDK_BUILD_SHARED)
    set(QWI_LIBRARY_TYPE SHARED)
    set(QWI_CONFIG_DEPENDENCIES "")
else()
    set(QWI_LIBRARY_TYPE STATIC)
    # A static consumer needs the dependency packages at link time; a shared
    # SDK resolves them through its own dynamic dependencies.
    set(QWI_CONFIG_DEPENDENCIES
        "find_dependency(QuirewiseImage CONFIG)\nfind_dependency(QuirewisePixel CONFIG)\nfind_dependency(QuirewiseIr CONFIG)")
endif()

# CI/Check can provide reviewed source checkouts instead of an installed
# prefix.  In that superbuild mode the Image (including its ImageIr dialect),
# Pixel and IR targets are built in-tree from the supplied source directories.
# Normal installed-package consumers keep the find_package path below.
if(QUIREWISE_IMAGE_SOURCE_DIR OR QUIREWISE_PIXEL_SOURCE_DIR OR QUIREWISE_IR_SOURCE_DIR)
    foreach(_qw_sdk_dep IMAGE PIXEL IR)
        if(NOT QUIREWISE_${_qw_sdk_dep}_SOURCE_DIR)
            message(FATAL_ERROR
                "In-tree dependencies require QUIREWISE_IMAGE_SOURCE_DIR, "
                "QUIREWISE_PIXEL_SOURCE_DIR and QUIREWISE_IR_SOURCE_DIR together")
        endif()
    endforeach()
    set(QUIREWISE_IMAGE_BUILD_IR_DIALECT ON CACHE BOOL "" FORCE)
    set(QUIREWISE_IR_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(QUIREWISE_PIXEL_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(QUIREWISE_PIXEL_BUILD_BENCH OFF CACHE BOOL "" FORCE)
    set(_qw_sdk_saved_testing ${BUILD_TESTING})
    set(BUILD_TESTING OFF)
    add_subdirectory("${QUIREWISE_IR_SOURCE_DIR}"
        "${CMAKE_CURRENT_BINARY_DIR}/deps/quirewise-ir" EXCLUDE_FROM_ALL)
    add_subdirectory("${QUIREWISE_PIXEL_SOURCE_DIR}"
        "${CMAKE_CURRENT_BINARY_DIR}/deps/quirewise-pixel" EXCLUDE_FROM_ALL)
    add_subdirectory("${QUIREWISE_IMAGE_SOURCE_DIR}"
        "${CMAKE_CURRENT_BINARY_DIR}/deps/quirewise-image" EXCLUDE_FROM_ALL)
    set(BUILD_TESTING ${_qw_sdk_saved_testing})
endif()

add_subdirectory(native)

if(BUILD_TESTING AND QUIREWISE_IMAGE_SDK_BUILD_TESTS)
    add_subdirectory(tests)
endif()

if(QUIREWISE_IMAGE_SDK_BUILD_EXAMPLES)
    add_subdirectory(examples/c)
endif()
