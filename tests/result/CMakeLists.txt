atlas_exception_free_directory()
add_executable(atlas_result_tests result_tests.cpp)
target_link_libraries(atlas_result_tests PRIVATE atlas::result GTest::gtest_main)
atlas_configure_test(atlas_result_tests)
gtest_discover_tests(atlas_result_tests DISCOVERY_MODE PRE_TEST DISCOVERY_TIMEOUT 30
    PROPERTIES LABELS result TIMEOUT 30)
