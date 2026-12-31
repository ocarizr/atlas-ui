atlas_exception_free_directory()
add_executable(atlas_jobs_overhead_benchmark main.cpp overhead_study.cpp scope_study.cpp allocation_paths.cpp
    ../jobs/allocation_counter.cpp ../jobs/allocation_counter_check.cpp)
if(NOT ATLAS_OVERHEAD_BASELINE)
    target_sources(atlas_jobs_overhead_benchmark PRIVATE trace_probe.cpp workload_trace.cpp)
endif()
target_link_libraries(atlas_jobs_overhead_benchmark PRIVATE atlas::jobs_diagnostics)
target_compile_definitions(atlas_jobs_overhead_benchmark PRIVATE
    $<$<BOOL:${ATLAS_OVERHEAD_BASELINE}>:ATLAS_OVERHEAD_BASELINE>
    ATLAS_OVERHEAD_COMPILER="${CMAKE_CXX_COMPILER_ID}-${CMAKE_CXX_COMPILER_VERSION}"
    ATLAS_OVERHEAD_CONFIGURATION="$<CONFIG>")
atlas_configure_target(atlas_jobs_overhead_benchmark)
atlas_link_allocation_runtime(atlas_jobs_overhead_benchmark)

# A replacement allocator with allocation headers must never link into primary timing probes.
add_executable(atlas_jobs_memory_benchmark memory_study.cpp memory_counter.cpp)
target_link_libraries(atlas_jobs_memory_benchmark PRIVATE atlas::jobs)
atlas_configure_target(atlas_jobs_memory_benchmark)
atlas_link_allocation_runtime(atlas_jobs_memory_benchmark)
add_executable(atlas_jobs_ownership_benchmark audit_memory.cpp audit_backlog.cpp memory_counter.cpp)
atlas_link_allocation_runtime(atlas_jobs_ownership_benchmark)
add_executable(atlas_jobs_latency_benchmark audit_latency.cpp)
foreach(target atlas_jobs_ownership_benchmark atlas_jobs_latency_benchmark)
    target_link_libraries(${target} PRIVATE atlas::jobs_diagnostics)
    atlas_configure_target(${target})
    if(BUILD_TESTING)
        add_test(NAME ${target}.smoke COMMAND ${target})
        set_tests_properties(${target}.smoke PROPERTIES LABELS jobs-diagnostics TIMEOUT 90)
    endif()
endforeach()
if(BUILD_TESTING)
    find_package(Python3 3.12 REQUIRED COMPONENTS Interpreter)
    add_test(NAME jobs-log-backlog.smoke COMMAND atlas_jobs_ownership_benchmark --backlog)
    set_tests_properties(jobs-log-backlog.smoke PROPERTIES LABELS jobs-diagnostics TIMEOUT 30)
    add_test(NAME jobs-overhead.smoke COMMAND atlas_jobs_overhead_benchmark --smoke)
    set_tests_properties(jobs-overhead.smoke PROPERTIES LABELS jobs-diagnostics TIMEOUT 60)
    add_test(NAME jobs-overhead.schema COMMAND "${Python3_EXECUTABLE}" -m scripts.dev.job_profile_report
        --validate $<TARGET_FILE:atlas_jobs_overhead_benchmark>)
    set_tests_properties(jobs-overhead.schema PROPERTIES LABELS jobs-diagnostics TIMEOUT 60
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")
    add_test(NAME jobs-memory.smoke COMMAND atlas_jobs_memory_benchmark)
    set_tests_properties(jobs-memory.smoke PROPERTIES LABELS jobs-diagnostics TIMEOUT 30)
endif()
