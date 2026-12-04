add_executable(atlas_jobs_overhead_benchmark main.cpp overhead_study.cpp scope_study.cpp allocation_paths.cpp
    ../jobs/allocation_counter.cpp ../jobs/allocation_counter_check.cpp)
if(NOT ATLAS_OVERHEAD_BASELINE)
    target_sources(atlas_jobs_overhead_benchmark PRIVATE trace_probe.cpp)
endif()
target_link_libraries(atlas_jobs_overhead_benchmark PRIVATE atlas::jobs_diagnostics)
target_compile_definitions(atlas_jobs_overhead_benchmark PRIVATE
    $<$<BOOL:${ATLAS_OVERHEAD_BASELINE}>:ATLAS_OVERHEAD_BASELINE>
    ATLAS_OVERHEAD_COMPILER="${CMAKE_CXX_COMPILER_ID}-${CMAKE_CXX_COMPILER_VERSION}"
    ATLAS_OVERHEAD_CONFIGURATION="$<CONFIG>")
atlas_configure_target(atlas_jobs_overhead_benchmark)
if(BUILD_TESTING)
    find_package(Python3 3.12 REQUIRED COMPONENTS Interpreter)
    add_test(NAME jobs-overhead.smoke COMMAND atlas_jobs_overhead_benchmark --smoke)
    set_tests_properties(jobs-overhead.smoke PROPERTIES LABELS jobs-diagnostics TIMEOUT 60)
    add_test(NAME jobs-overhead.schema COMMAND "${Python3_EXECUTABLE}" -m scripts.dev.job_profile_report
        --validate $<TARGET_FILE:atlas_jobs_overhead_benchmark>)
    set_tests_properties(jobs-overhead.schema PROPERTIES LABELS jobs-diagnostics TIMEOUT 60
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")
endif()
