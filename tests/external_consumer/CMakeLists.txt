cmake_minimum_required(VERSION 3.21)
project(QuirewiseImageSdkExternalConsumer LANGUAGES C CXX)

# A standalone external consumer of the INSTALLED Quirewise Image SDK.
# Configure with CMAKE_PREFIX_PATH pointing at the SDK install prefix plus its
# dependency prefixes (QuirewiseImage/QuirewiseIr/QuirewisePixel and the
# transitive Quirewise packages):
#
#   cmake -S tests/external_consumer -B build-consumer -G Ninja \
#     -DCMAKE_PREFIX_PATH="<sdk-install-prefix>;<dependency-prefixes>"
#   cmake --build build-consumer
#   ./build-consumer/qwi_external_c
#   ./build-consumer/qwi_external_cpp

find_package(QuirewiseImageSdk CONFIG REQUIRED)

add_executable(qwi_external_c consumer.c)
target_compile_features(qwi_external_c PRIVATE c_std_11)
target_link_libraries(qwi_external_c PRIVATE Quirewise::ImageSdk)

add_executable(qwi_external_cpp consumer.cpp)
target_compile_features(qwi_external_cpp PRIVATE cxx_std_17)
target_link_libraries(qwi_external_cpp PRIVATE Quirewise::ImageSdk)

foreach(_qwi_consumer IN ITEMS qwi_external_c qwi_external_cpp)
    if(MSVC)
        target_compile_options(${_qwi_consumer} PRIVATE /W4)
    else()
        target_compile_options(${_qwi_consumer} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endforeach()
