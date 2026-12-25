atlas_exception_free_directory()
if(ATLAS_BUILD_WINDOWS_INTEGRATION)
    add_executable(atlas_renderer_upload_study main.cpp)
    target_link_libraries(atlas_renderer_upload_study PRIVATE atlas::renderer)
    atlas_configure_target(atlas_renderer_upload_study)
    if(BUILD_TESTING)
        add_test(NAME renderer_upload_study_smoke COMMAND atlas_renderer_upload_study --smoke)
        add_test(NAME renderer_upload_study_invalid_option COMMAND ${CMAKE_COMMAND}
            "-Dprogram=$<TARGET_FILE:atlas_renderer_upload_study>" -Dexpected_status=1
            -P "${PROJECT_SOURCE_DIR}/cmake/check_benchmark_usage.cmake")
        set_tests_properties(renderer_upload_study_invalid_option PROPERTIES LABELS renderer TIMEOUT 30)
        set_tests_properties(renderer_upload_study_smoke PROPERTIES LABELS renderer TIMEOUT 120)
    endif()
endif()
