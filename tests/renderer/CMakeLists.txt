atlas_exception_free_directory()
add_executable(atlas_renderer_tests renderer_contract_tests.cpp resource_contract_tests.cpp pass_contract_tests.cpp)
target_sources(atlas_renderer_tests PRIVATE recording_plan_tests.cpp)
target_include_directories(atlas_renderer_tests PRIVATE ${PROJECT_SOURCE_DIR}/libs/renderer/src ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(atlas_renderer_tests PRIVATE atlas::renderer GTest::gtest_main)
if(ATLAS_BUILD_WINDOWS_INTEGRATION)
    target_sources(atlas_renderer_tests PRIVATE ../platform/windows/renderer/upload_batch_tests.cpp
        ../platform/windows/renderer/checked_resource_tests.cpp)
    target_sources(atlas_renderer_tests PRIVATE ../platform/windows/renderer/upload_ring_tests.cpp)
    target_sources(atlas_renderer_tests PRIVATE ../platform/windows/renderer/upload_cancellation_tests.cpp)
    # Build the native studies for CTest without selecting their targets in portable CI.
    if(ATLAS_BUILD_BENCHMARKS)
        add_dependencies(atlas_renderer_tests atlas_renderer_batching_study atlas_renderer_upload_study)
    endif()
    target_sources(atlas_renderer_tests PRIVATE ../platform/windows/renderer/batching_geometry_tests.cpp
        ../platform/windows/renderer_batching/geometry.cpp)
    target_include_directories(atlas_renderer_tests PRIVATE ${PROJECT_SOURCE_DIR}/tests/platform/windows/renderer_batching)
    target_sources(atlas_renderer_tests PRIVATE ../platform/windows/renderer/graphics_state_cache_tests.cpp)
    target_sources(atlas_renderer_tests PRIVATE ../platform/windows/renderer/pass_binding_tests.cpp)
    target_sources(atlas_renderer_tests PRIVATE ../platform/windows/renderer/device_loss_tests.cpp)
    target_sources(atlas_renderer_tests PRIVATE ../platform/windows/renderer/gpu_timing_tests.cpp)
    target_sources(atlas_renderer_tests PRIVATE ../platform/windows/renderer/occlusion_tests.cpp)
    target_sources(atlas_renderer_tests PRIVATE ../platform/windows/renderer/presentation_tests.cpp
        ../platform/windows/renderer/diagnostics_tests.cpp)
    target_sources(atlas_renderer_tests PRIVATE ../platform/windows/renderer/resource_transfer_tests.cpp
        ../platform/windows/renderer/pass_execution_tests.cpp
        ../platform/windows/renderer/format_tests.cpp
        ../platform/windows/renderer/pass_validation_tests.cpp
        ../platform/windows/renderer/pass_shader_tests.cpp
        ../platform/windows/renderer/pass_presentation_tests.cpp
        ../platform/windows/renderer/pass_attachment_tests.cpp
        ../platform/windows/renderer/resource_lifetime_tests.cpp ../platform/windows/renderer/resource_readiness_tests.cpp)
    target_include_directories(atlas_renderer_tests PRIVATE ${PROJECT_SOURCE_DIR}/libs/renderer/src
        ${PROJECT_SOURCE_DIR}/libs/window/src ${PROJECT_SOURCE_DIR}/libs/platform/windows/renderer)
    target_link_libraries(atlas_renderer_tests PRIVATE GPUOpen::D3D12MemoryAllocator)
    target_compile_definitions(atlas_renderer_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 D3D12MA_D3D12_HEADERS_ALREADY_INCLUDED)
    add_custom_command(TARGET atlas_renderer_tests POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "$<TARGET_FILE:Microsoft::DXIL>" "$<TARGET_FILE_DIR:atlas_renderer_tests>")
endif()
atlas_configure_test(atlas_renderer_tests)
# Instrumented cold startup on hosted runners needs a separate discovery budget.
gtest_discover_tests(atlas_renderer_tests DISCOVERY_MODE PRE_TEST DISCOVERY_TIMEOUT 30
    PROPERTIES LABELS renderer TIMEOUT 30)
