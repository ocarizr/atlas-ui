atlas_exception_free_directory()
if(ATLAS_BUILD_WINDOWS_INTEGRATION)
    # Keep the experimental SDK implementation inside the native integration boundary.
    set(study_sources ${PROJECT_SOURCE_DIR}/tests/platform/windows/renderer_batching)
    add_executable(atlas_renderer_batching_study ${study_sources}/main.cpp ${study_sources}/geometry.cpp
        ${study_sources}/pipeline.cpp ${study_sources}/setup.cpp ${study_sources}/execution.cpp
        ${study_sources}/verification.cpp)
    target_link_libraries(atlas_renderer_batching_study PRIVATE atlas::renderer GPUOpen::D3D12MemoryAllocator)
    target_include_directories(atlas_renderer_batching_study PRIVATE
        ${PROJECT_SOURCE_DIR}/libs/renderer/src ${PROJECT_SOURCE_DIR}/libs/window/src
        ${PROJECT_SOURCE_DIR}/libs/platform/windows/renderer)
    target_compile_definitions(atlas_renderer_batching_study PRIVATE
        WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 D3D12MA_D3D12_HEADERS_ALREADY_INCLUDED)
    atlas_configure_target(atlas_renderer_batching_study)
    add_custom_command(TARGET atlas_renderer_batching_study POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "$<TARGET_FILE:Microsoft::DXIL>" "$<TARGET_FILE_DIR:atlas_renderer_batching_study>")
    if(BUILD_TESTING)
        add_test(NAME renderer_batching_study_invalid_option COMMAND ${CMAKE_COMMAND}
            "-Dprogram=$<TARGET_FILE:atlas_renderer_batching_study>" -Dexpected_status=2
            -P "${PROJECT_SOURCE_DIR}/cmake/check_benchmark_usage.cmake")
        set_tests_properties(renderer_batching_study_invalid_option PROPERTIES LABELS renderer TIMEOUT 30)
        add_test(NAME renderer_batching_study_smoke COMMAND atlas_renderer_batching_study --warp --smoke)
        set_tests_properties(renderer_batching_study_smoke PROPERTIES LABELS renderer TIMEOUT 120)
    endif()
endif()
