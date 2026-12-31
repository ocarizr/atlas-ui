atlas_exception_free_directory()
add_executable(atlas_memory_integration_tests consumer_tests.cpp streaming_pressure_tests.cpp)
target_link_libraries(atlas_memory_integration_tests PRIVATE
    atlas::memory atlas::jobs atlas::streaming GTest::gtest_main)
target_include_directories(atlas_memory_integration_tests PRIVATE ${PROJECT_SOURCE_DIR}/tests/streaming)
if(ATLAS_BUILD_WINDOWS_INTEGRATION)
    target_sources(atlas_memory_integration_tests PRIVATE ../platform/windows/memory_integration/renderer_jobs_tests.cpp)
    target_link_libraries(atlas_memory_integration_tests PRIVATE atlas::renderer atlas::jobs_diagnostics)
endif()
atlas_configure_test(atlas_memory_integration_tests)
gtest_discover_tests(atlas_memory_integration_tests DISCOVERY_MODE PRE_TEST DISCOVERY_TIMEOUT 30
    PROPERTIES LABELS memory-integration TIMEOUT 20)

# Keep replacement allocation operators out of the PMR consumer and renderer tests.
set(counter_dir "${PROJECT_SOURCE_DIR}/benchmarks/jobs")
add_executable(atlas_memory_failure_tests failure_tests.cpp
    "${counter_dir}/allocation_counter.cpp" "${counter_dir}/allocation_counter_check.cpp")
target_include_directories(atlas_memory_failure_tests PRIVATE "${counter_dir}")
target_link_libraries(atlas_memory_failure_tests PRIVATE atlas::memory atlas::diagnostics GTest::gtest_main)
atlas_configure_test(atlas_memory_failure_tests)
atlas_link_allocation_runtime(atlas_memory_failure_tests)
gtest_discover_tests(atlas_memory_failure_tests DISCOVERY_MODE PRE_TEST DISCOVERY_TIMEOUT 30
    PROPERTIES LABELS memory-integration TIMEOUT 20)
