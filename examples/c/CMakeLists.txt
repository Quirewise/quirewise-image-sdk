# Native C example: links the in-tree Quirewise::ImageSdk target.
add_executable(qwi_consumer qwi_consumer.c)
target_compile_features(qwi_consumer PRIVATE c_std_11)
target_link_libraries(qwi_consumer PRIVATE Quirewise::ImageSdk)
if(MSVC)
    target_compile_options(qwi_consumer PRIVATE /W4)
else()
    target_compile_options(qwi_consumer PRIVATE -Wall -Wextra -Wpedantic)
endif()
