# Fuzz targets for libFuzzer (the ci-fuzz preset). Each one reads data that a server, a host or a
# file can supply. fuzz_launch_order.cpp is only in the fork.
foreach(target fuzz_catalog_page fuzz_settings fuzz_launch_order)
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${target}.cpp)
        add_executable(${target} ${target}.cpp)
        target_include_directories(${target} PRIVATE ${PROJECT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/include)
        target_link_libraries(${target} PRIVATE romm_http)
        target_link_options(${target} PRIVATE -fsanitize=fuzzer)
    endif()
endforeach()
