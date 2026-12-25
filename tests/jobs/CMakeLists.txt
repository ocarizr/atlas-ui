add_executable(atlas_jobs_tests execution_tests.cpp failure_tests.cpp lifecycle_tests.cpp
    graph_execution_tests.cpp graph_failure_tests.cpp graph_outcome_tests.cpp graph_validation_tests.cpp
    graph_lifecycle_tests.cpp graph_concurrency_tests.cpp dispatch_tests.cpp child_task_tests.cpp
    task_lifetime_tests.cpp task_cycle_tests.cpp range_task_tests.cpp range_policy_tests.cpp task_lifecycle_tests.cpp
    task_failure_tests.cpp typed_task_tests.cpp context_dispatch_tests.cpp access_sanitizer_tests.cpp
    range_sanitizer_tests.cpp sanitizer_lifecycle_tests.cpp scratch_tests.cpp trace_tests.cpp
    phased_workload_tests.cpp scratch_concurrency_tests.cpp incremental_workload_tests.cpp
    priority_tests.cpp cancellation_tests.cpp
    cancellation_scope_tests.cpp
    mixed_priority_tests.cpp
    cancellation_lifecycle_tests.cpp
    completion_callback_tests.cpp
    callback_scope_tests.cpp callback_lifecycle_tests.cpp
    callback_validation_tests.cpp callback_parallel_tests.cpp
    callback_outcome_tests.cpp
    callback_independence_tests.cpp
    completion_wait_tests.cpp
    observer_tests.cpp admission_tests.cpp admission_scope_tests.cpp
    admission_concurrency_tests.cpp profile_tests.cpp wakeup_tests.cpp task_storage_tests.cpp
    late_callback_storage_tests.cpp context_ownership_tests.cpp worker_wait_tests.cpp prepared_chain_tests.cpp
    targeted_wait_tests.cpp
    range_admission_tests.cpp
    prepared_queue_tests.cpp
    "${PROJECT_SOURCE_DIR}/benchmarks/jobs/phased_workload.cpp")
target_include_directories(atlas_jobs_tests PRIVATE "${PROJECT_SOURCE_DIR}/benchmarks/jobs")
target_link_libraries(atlas_jobs_tests PRIVATE atlas::jobs GTest::gtest_main)
atlas_configure_test(atlas_jobs_tests NO_EXCEPTIONS)
include(GoogleTest)
gtest_discover_tests(atlas_jobs_tests
    DISCOVERY_MODE PRE_TEST DISCOVERY_TIMEOUT 30
    PROPERTIES LABELS jobs TIMEOUT 20)

# Ordinary request counting is confined to this executable.
add_executable(atlas_jobs_storage_failure_tests storage_failure_tests.cpp range_storage_failure_tests.cpp allocation_faults.cpp)
target_link_libraries(atlas_jobs_storage_failure_tests PRIVATE atlas::jobs GTest::gtest_main)
atlas_link_allocation_runtime(atlas_jobs_storage_failure_tests)
atlas_configure_test(atlas_jobs_storage_failure_tests NO_EXCEPTIONS)
gtest_discover_tests(atlas_jobs_storage_failure_tests
    DISCOVERY_MODE PRE_TEST DISCOVERY_TIMEOUT 30
    PROPERTIES LABELS jobs TIMEOUT 20)
