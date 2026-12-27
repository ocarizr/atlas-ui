atlas_exception_free_directory()
add_executable(atlas_application_tests entry_point_tests.cpp project_descriptor_tests.cpp bundle_settings_tests.cpp
    runtime_literal_tests.cpp)
target_link_libraries(atlas_application_tests PRIVATE atlas::application GTest::gtest_main)
atlas_configure_test(atlas_application_tests)
gtest_discover_tests(atlas_application_tests DISCOVERY_MODE PRE_TEST DISCOVERY_TIMEOUT 30
    PROPERTIES LABELS application TIMEOUT 15)
