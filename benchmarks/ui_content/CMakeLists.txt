add_executable(atlas_ui_prepared_benchmark prepared_benchmark.cpp)
target_link_libraries(atlas_ui_prepared_benchmark PRIVATE atlas::ui_content)
atlas_configure_target(atlas_ui_prepared_benchmark NO_EXCEPTIONS)

add_executable(atlas_ui_readiness_benchmark readiness_benchmark.cpp readiness_scenarios.cpp)
target_sources(atlas_ui_readiness_benchmark PRIVATE ../jobs/allocation_counter.cpp ../jobs/allocation_counter_check.cpp)
target_link_libraries(atlas_ui_readiness_benchmark PRIVATE atlas::ui_content)
target_compile_definitions(atlas_ui_readiness_benchmark PRIVATE
    ATLAS_READINESS_BUILD="$<CONFIG>"
    ATLAS_READINESS_COMPILER="${CMAKE_CXX_COMPILER_ID}-${CMAKE_CXX_COMPILER_VERSION}")
atlas_configure_target(atlas_ui_readiness_benchmark NO_EXCEPTIONS)
atlas_link_allocation_runtime(atlas_ui_readiness_benchmark)
if(BUILD_TESTING)
    add_test(NAME ui_prepared_benchmark_smoke COMMAND atlas_ui_prepared_benchmark --smoke)
    set_tests_properties(ui_prepared_benchmark_smoke PROPERTIES LABELS ui-content TIMEOUT 30)
    add_test(NAME ui_readiness_smoke COMMAND atlas_ui_readiness_benchmark --smoke)
    set_tests_properties(ui_readiness_smoke PROPERTIES LABELS ui-content TIMEOUT 30)
    add_test(NAME ui_readiness_dense_memory COMMAND atlas_ui_readiness_benchmark --dense-smoke)
    set_tests_properties(ui_readiness_dense_memory PROPERTIES LABELS ui-content TIMEOUT 180)
    add_test(NAME ui_readiness_load_smoke COMMAND atlas_ui_readiness_benchmark --load-smoke)
    set_tests_properties(ui_readiness_load_smoke PROPERTIES LABELS ui-content TIMEOUT 60)
endif()

add_executable(atlas_ui_generation_benchmark generation_benchmark.cpp
    virtual_generation_benchmark.cpp
    ../jobs/allocation_counter.cpp ../jobs/allocation_counter_check.cpp)
target_link_libraries(atlas_ui_generation_benchmark PRIVATE atlas::ui_content)
atlas_configure_target(atlas_ui_generation_benchmark NO_EXCEPTIONS)
atlas_link_allocation_runtime(atlas_ui_generation_benchmark)
if(BUILD_TESTING)
    add_test(NAME ui_generation_benchmark_smoke COMMAND atlas_ui_generation_benchmark --smoke)
    set_tests_properties(ui_generation_benchmark_smoke PROPERTIES LABELS ui-content TIMEOUT 30)
endif()
