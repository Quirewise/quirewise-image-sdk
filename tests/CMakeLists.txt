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
find_package(QuirewiseIr CONFIG REQUIRED)
find_package(QuirewiseImage CONFIG REQUIRED)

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
endfunction()

qwi_register_c_test(qwi_abi_test)
qwi_register_c_test(qwi_lifecycle_test)
qwi_register_c_test(qwi_png_test)
qwi_register_c_test(qwi_edit_test)
qwi_register_c_test(qwi_ir_test)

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
