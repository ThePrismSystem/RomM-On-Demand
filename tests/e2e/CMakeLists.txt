# End-to-end tests against a real RomM server. ci/romm-server.sh starts one; without ROMM_E2E_ENV
# the tests skip. test_e2e_fork.cpp is only in the fork.
add_executable(romm_e2e_tests test_e2e.cpp)
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/test_e2e_fork.cpp)
    target_sources(romm_e2e_tests PRIVATE test_e2e_fork.cpp)
endif()
target_link_libraries(romm_e2e_tests PRIVATE romm nlohmann_json::nlohmann_json GTest::gtest_main)
gtest_discover_tests(romm_e2e_tests PROPERTIES LABELS e2e)
