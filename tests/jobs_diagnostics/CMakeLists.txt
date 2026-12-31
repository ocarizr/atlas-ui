atlas_exception_free_directory()
add_executable(atlas_jobs_diagnostics_tests integration_tests.cpp causal_trace_tests.cpp
    causal_validation_tests.cpp probe_lifecycle_tests.cpp retention_tests.cpp)
target_link_libraries(atlas_jobs_diagnostics_tests PRIVATE atlas::jobs_diagnostics GTest::gtest_main)
atlas_configure_test(atlas_jobs_diagnostics_tests)
include(GoogleTest)
gtest_discover_tests(atlas_jobs_diagnostics_tests DISCOVERY_MODE PRE_TEST DISCOVERY_TIMEOUT 30
    PROPERTIES LABELS jobs-diagnostics TIMEOUT 20)
