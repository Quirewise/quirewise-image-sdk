# Quirewise Image SDK - native C test suite and fake shared objects used by
# the Dart wrong-library rejection tests.
#
# The C tests link the in-tree Quirewise::ImageSdk target.  They are also the
# regression suite run under ASan/LSan by tests/scripts/verify_install.sh.
# They do not need the installed prefix; the external consumer under
# tests/external_consumer covers find_package() + installed headers/libs.

get_filename_component(QWI_ROOT_DIR "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(QWI_TEST_FIXTURE_DIR "${CMAKE_CURRENT_LIST_DIR}/fixtures")

# Imported targets are directory-scoped in CMake; locate the IR/Image targets
# again here for the fixture helper (the SDK target itself is created in the
# native/ subdirectory and is globally visible as Quirewise::ImageSdk).
if(NOT TARGET Quirewise::Ir)
    find_package(QuirewiseIr CONFIG REQUIRED)
endif()
if(NOT TARGET Quirewise::Image)
    find_package(QuirewiseImage CONFIG REQUIRED)
endif()

# In a shared build the test executables load the SDK and its runtime
# dependencies (Quirewise Image/ImageIr/IR/Pixel plus the installed M0-style
# packages) from their install prefixes.  Those prefixes are not all embedded
# as RUNPATHs in third-party shared objects, so point CTest at them through
# LD_LIBRARY_PATH when the build was configured with CMAKE_PREFIX_PATH (the
# documented configure command does).  Static builds need nothing extra.
set(QWI_TEST_ENVIRONMENT "")
if(QUIREWISE_IMAGE_SDK_BUILD_SHARED AND UNIX AND NOT APPLE)
    set(_qwi_runtime_dirs "")
    foreach(_qwi_prefix IN LISTS CMAKE_PREFIX_PATH)
        if(EXISTS "${_qwi_prefix}/lib")
            list(APPEND _qwi_runtime_dirs "${_qwi_prefix}/lib")
        endif()
    endforeach()
    foreach(_qwi_dir IN ITEMS "${QuirewiseImage_DIR}" "${QuirewiseIr_DIR}")
        if(_qwi_dir)
            get_filename_component(_qwi_prefix "${_qwi_dir}/../../.." ABSOLUTE)
            if(EXISTS "${_qwi_prefix}/lib")
                list(APPEND _qwi_runtime_dirs "${_qwi_prefix}/lib")
            endif()
        endif()
    endforeach()
    list(REMOVE_DUPLICATES _qwi_runtime_dirs)
    string(JOIN ":" _qwi_ld_path ${_qwi_runtime_dirs})
    if(_qwi_ld_path)
        set(QWI_TEST_ENVIRONMENT "LD_LIBRARY_PATH=${_qwi_ld_path}")
    endif()
endif()

function(qwi_register_c_test name)
    add_executable(${name} "${CMAKE_CURRENT_LIST_DIR}/native/${name}.c")
    target_compile_features(${name} PRIVATE c_std_11)
    target_compile_definitions(${name} PRIVATE
        QWI_TEST_FIXTURE_DIR="${QWI_TEST_FIXTURE_DIR}")
    target_link_libraries(${name} PRIVATE Quirewise::ImageSdk)
    if(MSVC)
        target_compile_options(${name} PRIVATE /W4)
    else()
        target_compile_options(${name} PRIVATE -Wall -Wextra -Wpedantic -Wshadow)
    endif()
    add_test(NAME ${name} COMMAND ${name})
    if(WIN32 AND QUIREWISE_IMAGE_SDK_BUILD_SHARED)
        # Tests and the SDK DLL are built in separate directories. Prefer
        # this configuration's SDK even if another version is on PATH.
        if(CMAKE_VERSION VERSION_GREATER_EQUAL "3.22")
            set_tests_properties(${name} PROPERTIES ENVIRONMENT_MODIFICATION
                "PATH=path_list_prepend:$<TARGET_FILE_DIR:Quirewise::ImageSdk>")
        else()
            string(REPLACE ";" "\\;" _qwi_path "$ENV{PATH}")
            set_tests_properties(${name} PROPERTIES ENVIRONMENT
                "PATH=$<TARGET_FILE_DIR:Quirewise::ImageSdk>\\;${_qwi_path}")
        endif()
    elseif(QWI_TEST_ENVIRONMENT)
        set_tests_properties(${name} PROPERTIES ENVIRONMENT "${QWI_TEST_ENVIRONMENT}")
    endif()
endfunction()

qwi_register_c_test(qwi_abi_test)
qwi_register_c_test(qwi_lifecycle_test)
qwi_register_c_test(qwi_png_test)
qwi_register_c_test(qwi_precision_test)
qwi_register_c_test(qwi_owned_test)
qwi_register_c_test(qwi_preview_test)
qwi_register_c_test(qwi_browse_test)
qwi_register_c_test(qwi_view_test)
qwi_register_c_test(qwi_view_budget_test)
qwi_register_c_test(qwi_async_test)
qwi_register_c_test(qwi_timeline_test)
qwi_register_c_test(qwi_edit_test)
qwi_register_c_test(qwi_ir_test)
qwi_register_c_test(qwi_jpeg_test)
qwi_register_c_test(qwi_transform_test)
qwi_register_c_test(qwi_rotate_angle_test)
qwi_register_c_test(qwi_m7_test)

# Wrong-library fakes for the real Dart FFI loader tests.  These are test
# artefacts only: they are NOT installed and never linked into the SDK.
# Outputs: ${CMAKE_BINARY_DIR}/test-fakes/ (the Dart test runner is told their
# paths through QWI_FAKE_WRONG_ABI / QWI_FAKE_WRONG_IDENTITY).
add_library(qwi_fake_wrong_abi SHARED fakes/fake_wrong_abi.c)
add_library(qwi_fake_wrong_identity SHARED fakes/fake_wrong_identity.c)
foreach(_qwi_fake IN ITEMS qwi_fake_wrong_abi qwi_fake_wrong_identity)
    set_target_properties(${_qwi_fake} PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test-fakes"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test-fakes"
        ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test-fakes")
    target_compile_features(${_qwi_fake} PRIVATE c_std_11)
endforeach()

# Build a helper tool that turns any IR-encoded project fixture into the other
# encoding using only the public SDK and Quirewise::Ir + ImageIr (used once to
# produce tests/fixtures/host-32x16.qwb from host-32x16.qwir; kept in-tree so
# the binary fixture is reproducible without the SDK CLI).
if(QUIREWISE_IMAGE_SDK_BUILD_TESTS)
    add_executable(qwi_make_host_qwb tools/make_host_qwb.c)
    target_compile_features(qwi_make_host_qwb PRIVATE c_std_11)
    target_link_libraries(qwi_make_host_qwb PRIVATE Quirewise::Ir Quirewise::ImageIr)
    if(MSVC)
        target_compile_options(qwi_make_host_qwb PRIVATE /W4)
    else()
        target_compile_options(qwi_make_host_qwb PRIVATE -Wall -Wextra)
    endif()
endif()
