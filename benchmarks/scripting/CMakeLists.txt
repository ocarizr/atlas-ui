atlas_exception_free_directory()
add_executable(atlas_scripting_benchmark domain_benchmark.cpp)
target_link_libraries(atlas_scripting_benchmark PRIVATE atlas::scripting)
atlas_configure_target(atlas_scripting_benchmark)
if(BUILD_TESTING)
    add_test(NAME scripting_domain_benchmark_smoke COMMAND atlas_scripting_benchmark --smoke)
    add_test(NAME scripting_domain_benchmark_invalid_option COMMAND ${CMAKE_COMMAND}
        "-Dprogram=$<TARGET_FILE:atlas_scripting_benchmark>" -Dexpected_status=2
        -P "${PROJECT_SOURCE_DIR}/cmake/check_benchmark_usage.cmake")
    set_tests_properties(scripting_domain_benchmark_invalid_option PROPERTIES LABELS scripting TIMEOUT 30)
    set_tests_properties(scripting_domain_benchmark_smoke PROPERTIES LABELS scripting TIMEOUT 30)
endif()
