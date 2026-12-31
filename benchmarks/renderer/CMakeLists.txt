atlas_exception_free_directory()
if(renderer-jobs IN_LIST atlas_requested_components)
    add_executable(atlas_renderer_frame_benchmark frame_allocation_benchmark.cpp
        ../jobs/allocation_counter.cpp ../jobs/allocation_counter_check.cpp)
    target_link_libraries(atlas_renderer_frame_benchmark PRIVATE atlas::renderer)
    target_compile_definitions(atlas_renderer_frame_benchmark PRIVATE
        ATLAS_BENCHMARK_COMPILER="${CMAKE_CXX_COMPILER_ID}-${CMAKE_CXX_COMPILER_VERSION}-$<CONFIG>")
    atlas_configure_target(atlas_renderer_frame_benchmark)
    atlas_link_allocation_runtime(atlas_renderer_frame_benchmark)
    if(BUILD_TESTING)
        add_test(NAME renderer_frame_benchmark_invalid_option COMMAND ${CMAKE_COMMAND}
            "-Dprogram=$<TARGET_FILE:atlas_renderer_frame_benchmark>" -Dexpected_status=1
            -P "${PROJECT_SOURCE_DIR}/cmake/check_benchmark_usage.cmake")
        set_tests_properties(renderer_frame_benchmark_invalid_option PROPERTIES LABELS renderer-jobs TIMEOUT 30)
        add_test(NAME renderer_frame_benchmark_smoke
            COMMAND atlas_renderer_frame_benchmark --snapshot-only)
        set_tests_properties(renderer_frame_benchmark_smoke PROPERTIES
            LABELS renderer-jobs TIMEOUT 60)
    endif()
    add_executable(atlas_renderer_benchmark recording_benchmark.cpp range_policy_study.cpp
        ../jobs/allocation_counter.cpp ../jobs/allocation_counter_check.cpp)
    target_link_libraries(atlas_renderer_benchmark PRIVATE atlas::renderer_jobs atlas::streaming)
    target_compile_definitions(atlas_renderer_benchmark PRIVATE
        ATLAS_BENCHMARK_COMPILER="${CMAKE_CXX_COMPILER_ID}-${CMAKE_CXX_COMPILER_VERSION}-$<CONFIG>")
    atlas_configure_target(atlas_renderer_benchmark)
    atlas_link_allocation_runtime(atlas_renderer_benchmark)
    if(ATLAS_BUILD_WINDOWS_INTEGRATION)
        if(BUILD_TESTING)
            add_test(NAME renderer_range_policy_smoke COMMAND atlas_renderer_benchmark --policy-smoke --warp)
            set_tests_properties(renderer_range_policy_smoke PROPERTIES LABELS renderer-jobs TIMEOUT 60)
            add_test(NAME renderer_frame_storage_budget
                COMMAND atlas_renderer_frame_benchmark --verify-storage)
            set_tests_properties(renderer_frame_storage_budget PROPERTIES
                LABELS renderer-jobs TIMEOUT 90)
        endif()
        add_custom_command(TARGET atlas_renderer_frame_benchmark POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:Microsoft::DXIL>" "$<TARGET_FILE_DIR:atlas_renderer_frame_benchmark>")
        add_custom_command(TARGET atlas_renderer_benchmark POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:Microsoft::DXIL>" "$<TARGET_FILE_DIR:atlas_renderer_benchmark>")
    endif()
endif()
if(renderer-readiness IN_LIST atlas_requested_components)
    add_executable(atlas_rendering_memory_benchmark memory_host.cpp memory_recording.cpp
        memory_content.cpp ../jobs_diagnostics/memory_counter.cpp)
    target_link_libraries(atlas_rendering_memory_benchmark PRIVATE
        atlas::renderer_content atlas::renderer_jobs atlas::render_host)
    atlas_configure_target(atlas_rendering_memory_benchmark)
    atlas_link_allocation_runtime(atlas_rendering_memory_benchmark)
    if(BUILD_TESTING)
        add_test(NAME rendering_memory_host COMMAND atlas_rendering_memory_benchmark)
        set_tests_properties(rendering_memory_host PROPERTIES LABELS renderer-readiness TIMEOUT 60)
    endif()
    if(ATLAS_BUILD_WINDOWS_INTEGRATION)
        add_custom_command(TARGET atlas_rendering_memory_benchmark POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:Microsoft::DXIL>" "$<TARGET_FILE_DIR:atlas_rendering_memory_benchmark>")
        if(BUILD_TESTING)
            add_test(NAME rendering_memory_warp COMMAND atlas_rendering_memory_benchmark --warp)
            set_tests_properties(rendering_memory_warp PROPERTIES LABELS renderer-readiness TIMEOUT 120)
        endif()
    endif()
    add_executable(atlas_renderer_readiness_benchmark readiness_benchmark.cpp)
    target_link_libraries(atlas_renderer_readiness_benchmark PRIVATE atlas::renderer_content atlas::renderer_jobs atlas::render_host)
    atlas_configure_target(atlas_renderer_readiness_benchmark)
    if(BUILD_TESTING)
        add_test(NAME renderer_readiness_benchmark_invalid_option COMMAND ${CMAKE_COMMAND}
            "-Dprogram=$<TARGET_FILE:atlas_renderer_readiness_benchmark>" -Dexpected_status=1
            -P "${PROJECT_SOURCE_DIR}/cmake/check_benchmark_usage.cmake")
        set_tests_properties(renderer_readiness_benchmark_invalid_option PROPERTIES LABELS renderer-readiness TIMEOUT 30)
    endif()
    if(ATLAS_BUILD_WINDOWS_INTEGRATION)
        add_custom_command(TARGET atlas_renderer_readiness_benchmark POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:Microsoft::DXIL>" "$<TARGET_FILE_DIR:atlas_renderer_readiness_benchmark>")
    endif()
endif()
