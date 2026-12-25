atlas_exception_free_directory()
add_executable(atlas_mvvm_benchmark numeric_benchmark.cpp)
target_link_libraries(atlas_mvvm_benchmark PRIVATE atlas::mvvm)
atlas_configure_target(atlas_mvvm_benchmark)
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    # The MSVC chrono header instantiates standard-library exception handlers.
    target_compile_definitions(atlas_mvvm_benchmark PRIVATE _HAS_EXCEPTIONS=0)
endif()
if(BUILD_TESTING)
    add_test(NAME mvvm_numeric_probe COMMAND atlas_mvvm_benchmark --verify)
    set_tests_properties(mvvm_numeric_probe PROPERTIES LABELS mvvm TIMEOUT 30)
endif()

target_sources(atlas_mvvm_benchmark PRIVATE collection_benchmark.cpp)
