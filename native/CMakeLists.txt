# Quirewise Image SDK - native library target.
#
# Direct dependencies are the Image package targets (Quirewise::Image plus its
# optional dialect target Quirewise::ImageIr, used to register the
# org.quirewise.image types when saving/opening QWIR), Quirewise::Pixel and
# Quirewise::Ir.  PNG encoding/decoding is reached through Quirewise::Image's
# public pixels API; no PDF, PDF SDK or CLI target appears anywhere in this
# file or in the exported interface.

if(NOT TARGET Quirewise::Image)
    find_package(QuirewiseImage CONFIG REQUIRED)
endif()
if(NOT TARGET Quirewise::Pixel)
    find_package(QuirewisePixel CONFIG REQUIRED)
endif()
if(NOT TARGET Quirewise::Ir)
    find_package(QuirewiseIr CONFIG REQUIRED)
endif()

# The SDK compiles against the optional ImageIr dialect header installed by
# QuirewiseImage only when Image was built with
# -DQUIREWISE_IMAGE_BUILD_IR_DIALECT=ON.  Fail with the exact remedy instead
# of an obscure "quirewise/image/image_ir.h: No such file" compile error.
if(NOT TARGET Quirewise::ImageIr)
    message(FATAL_ERROR
        "Quirewise::ImageIr was not found in the QuirewiseImage package at "
        "'${QuirewiseImage_DIR}'.  Build and install libraries/quirewise-image with "
        "-DQUIREWISE_IMAGE_BUILD_IR_DIALECT=ON (and Quirewise::Ir available), then set "
        "CMAKE_PREFIX_PATH / QuirewiseImage_DIR to that install prefix.  A plain "
        "baseline Image install predating ImageIr is not sufficient.")
endif()

# M7: detect the Image streaming plan/session surface.  The SDK uses it when
# the installed Image headers provide it (persistent per-view session with
# index reuse, non-allocating plan for native/fallback decisions and per-call
# cost) and otherwise keeps the earlier stateless streaming path.  This keeps
# the SDK buildable against older Image installs while making the integration
# automatic once the new Image package is installed.
include(CheckCSourceCompiles)
unset(QWI_HAVE_IMAGE_STREAM_PLAN CACHE)
set(_qwi_save_required_includes "${CMAKE_REQUIRED_INCLUDES}")
# try_compile cannot resolve the parent project's build-interface targets.
foreach(_qwi_dependency Quirewise::Image Quirewise::Types)
    if(TARGET ${_qwi_dependency})
        get_target_property(_qwi_dirs ${_qwi_dependency} INTERFACE_INCLUDE_DIRECTORIES)
        foreach(_qwi_dir IN LISTS _qwi_dirs)
            if(_qwi_dir MATCHES "^[$]<BUILD_INTERFACE:(.*)>$")
                list(APPEND CMAKE_REQUIRED_INCLUDES "${CMAKE_MATCH_1}")
            elseif(IS_ABSOLUTE "${_qwi_dir}")
                list(APPEND CMAKE_REQUIRED_INCLUDES "${_qwi_dir}")
            endif()
        endforeach()
    endif()
endforeach()
check_c_source_compiles(
    "#include <quirewise/image/pixels.h>
     int main(void) {
         QwImagePixelsStreamPlan plan;
         QwImagePixelsStreamSession *session = 0;
         (void)plan; (void)session;
         return 0;
     }"
    QWI_HAVE_IMAGE_STREAM_PLAN)
set(CMAKE_REQUIRED_INCLUDES "${_qwi_save_required_includes}")
if(QWI_HAVE_IMAGE_STREAM_PLAN)
    message(STATUS "Quirewise Image SDK: M7 stream plan/session surface detected")
endif()

set(QWI_SOURCES
    src/qwi_abi.c
    src/qwi_error.c
    src/qwi_core.c
    src/qwi_project.c
    src/qwi_output.c
    src/qwi_preview.c
    src/qwi_browse_abi.c
    src/qwi_source.c
    src/qwi_view.c
    src/qwi_async.c
    src/qwi_cache.c
    src/qwi_timeline.c
    src/qwi_ir.c
    src/qwi_precision.c)

add_library(quirewise_image_sdk ${QWI_LIBRARY_TYPE} ${QWI_SOURCES})
if(QWI_HAVE_IMAGE_STREAM_PLAN)
    target_compile_definitions(quirewise_image_sdk PRIVATE QWI_HAVE_IMAGE_STREAM_PLAN=1)
endif()
add_library(Quirewise::ImageSdk ALIAS quirewise_image_sdk)
set_target_properties(quirewise_image_sdk PROPERTIES
    EXPORT_NAME ImageSdk
    OUTPUT_NAME quirewise_image_sdk
    POSITION_INDEPENDENT_CODE ON
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)
target_compile_features(quirewise_image_sdk PUBLIC c_std_11)
target_include_directories(quirewise_image_sdk
    PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")

# PRIVATE keeps dependency headers out of the public SDK interface; CMake still
# records the static link dependencies as $<LINK_ONLY:...> in the export.
target_link_libraries(quirewise_image_sdk
    PRIVATE Quirewise::Image Quirewise::ImageIr Quirewise::Pixel Quirewise::Ir)

if(QUIREWISE_IMAGE_SDK_BUILD_SHARED)
    target_compile_definitions(quirewise_image_sdk
        PRIVATE QWI_EXPORTS
        PUBLIC QWI_SHARED)
    if(WIN32)
        # Explicit export list: only qwi_* symbols are visible from the DLL.
        target_sources(quirewise_image_sdk PRIVATE cmake/quirewise_image_sdk.def)
        set_target_properties(quirewise_image_sdk PROPERTIES PREFIX "")
        if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
            # Ship a self-contained DLL: no libgcc_s or libwinpthread imports.
            target_link_options(quirewise_image_sdk PRIVATE -static)
        endif()
    else()
        # Preserve the relative installation layout of imported Quirewise
        # libraries. A source superbuild installs them beside the SDK.
        set(_qwi_rpath "$ORIGIN")
        get_property(_qwi_imports DIRECTORY PROPERTY IMPORTED_TARGETS)
        foreach(_qwi_dep IN LISTS _qwi_imports)
            if(NOT _qwi_dep MATCHES "^Quirewise::")
                continue()
            endif()
            get_target_property(_qwi_type "${_qwi_dep}" TYPE)
            if(NOT _qwi_type STREQUAL "SHARED_LIBRARY")
                continue()
            endif()
            get_target_property(_qwi_configs "${_qwi_dep}" IMPORTED_CONFIGURATIONS)
            set(_qwi_props IMPORTED_LOCATION)
            foreach(_qwi_config IN LISTS _qwi_configs)
                list(APPEND _qwi_props "IMPORTED_LOCATION_${_qwi_config}")
            endforeach()
            foreach(_qwi_prop IN LISTS _qwi_props)
                get_target_property(_qwi_file "${_qwi_dep}" "${_qwi_prop}")
                if(NOT IS_ABSOLUTE "${_qwi_file}")
                    continue()
                endif()
                get_filename_component(_qwi_dir "${_qwi_file}" DIRECTORY)
                file(RELATIVE_PATH _qwi_rel "${CMAKE_INSTALL_FULL_LIBDIR}" "${_qwi_dir}")
                # Crossing the filesystem root would effectively record
                # the entire build-host path (e.g. a default system
                # prefix and a dependency in a private staging directory).
                string(REGEX REPLACE "^([.][.]/)+" "" _qwi_tail "${_qwi_rel}")
                if(_qwi_rel AND NOT IS_ABSOLUTE "${_qwi_rel}"
                   AND NOT "/${_qwi_tail}" STREQUAL "${_qwi_dir}")
                    list(APPEND _qwi_rpath "$ORIGIN/${_qwi_rel}")
                endif()
            endforeach()
        endforeach()
        list(REMOVE_DUPLICATES _qwi_rpath)
        set_target_properties(quirewise_image_sdk PROPERTIES
            C_VISIBILITY_PRESET hidden
            VISIBILITY_INLINES_HIDDEN ON
            VERSION "${PROJECT_VERSION}"
            SOVERSION 1
            INSTALL_RPATH "${_qwi_rpath}"
            INSTALL_RPATH_USE_LINK_PATH FALSE)
        target_link_options(quirewise_image_sdk PRIVATE
            "-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/cmake/quirewise_image_sdk.map"
            # DT_RPATH also covers indirect dependencies of Image.
            "-Wl,--disable-new-dtags")
    endif()
endif()

if(MSVC)
    target_compile_options(quirewise_image_sdk PRIVATE /W4)
else()
    target_compile_options(quirewise_image_sdk PRIVATE -Wall -Wextra -Wpedantic
        -Wshadow -Wstrict-prototypes -Wmissing-prototypes)
    if(QUIREWISE_IMAGE_SDK_WERROR)
        target_compile_options(quirewise_image_sdk PRIVATE -Werror)
    endif()
endif()

# ---- Install / export ------------------------------------------------------

install(TARGETS quirewise_image_sdk EXPORT QuirewiseImageSdkTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
    INCLUDES DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
install(DIRECTORY include/ DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
install(EXPORT QuirewiseImageSdkTargets
    FILE QuirewiseImageSdkTargets.cmake
    NAMESPACE Quirewise::
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/QuirewiseImageSdk")

configure_package_config_file(
    cmake/QuirewiseImageSdkConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewiseImageSdkConfig.cmake"
    INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/QuirewiseImageSdk")
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewiseImageSdkConfigVersion.cmake"
    VERSION "${PROJECT_VERSION}"
    COMPATIBILITY SameMajorVersion)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewiseImageSdkConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewiseImageSdkConfigVersion.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/QuirewiseImageSdk")

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../README.md")
    install(FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/../README.md"
        "${CMAKE_CURRENT_SOURCE_DIR}/../CHANGELOG.md"
        "${CMAKE_CURRENT_SOURCE_DIR}/../LICENSE"
        "${CMAKE_CURRENT_SOURCE_DIR}/../NOTICE"
        DESTINATION "${CMAKE_INSTALL_DOCDIR}")
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../docs")
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../docs/"
        DESTINATION "${CMAKE_INSTALL_DOCDIR}/docs")
endif()
