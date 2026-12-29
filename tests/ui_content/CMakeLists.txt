include(../mvvm_content/fixture_generator.cmake)
set(model_fixture "${CMAKE_CURRENT_SOURCE_DIR}/../mvvm_content/data/hud.xml")
set(generated "${CMAKE_CURRENT_BINARY_DIR}/generated/$<CONFIG>/model.cpp")
atlas_generate_model_fixture("${generated}" "${model_fixture}" make_ui_content_fixture)
add_executable(atlas_ui_content_tests focus_navigation_tests.cpp xml_tests.cpp composition_tests.cpp composition_failure_tests.cpp
    animation_tests.cpp animation_transform_tests.cpp animation_transition_tests.cpp
    material_tests.cpp material_asset_tests.cpp event_action_tests.cpp flow_tests.cpp flow_runtime_tests.cpp
    flow_callable_tests.cpp prepared_flow_tests.cpp presentation_tests.cpp flow_presentation_tests.cpp flow_history_tests.cpp flow_typed_runtime_tests.cpp flow_viewport_tests.cpp flow_modeless_history_tests.cpp "${generated}")
target_include_directories(atlas_ui_content_tests PRIVATE ../../libs/ui/src)
target_sources(atlas_ui_content_tests PRIVATE scrollbar_tests.cpp)
target_sources(atlas_ui_content_tests PRIVATE palette_tests.cpp link_validation_tests.cpp)
target_sources(atlas_ui_content_tests PRIVATE palette_storage_tests.cpp)
target_sources(atlas_ui_content_tests PRIVATE grid_tests.cpp)
target_sources(atlas_ui_content_tests PRIVATE item_generation_tests.cpp)
target_sources(atlas_ui_content_tests PRIVATE generation_capacity_tests.cpp)
target_sources(atlas_ui_content_tests PRIVATE generation_resource_tests.cpp)
target_sources(atlas_ui_content_tests PRIVATE generation_geometry_tests.cpp)
target_sources(atlas_ui_content_tests PRIVATE generation_authoring_tests.cpp)
target_sources(atlas_ui_content_tests PRIVATE generation_runtime_tests.cpp)
target_compile_definitions(atlas_ui_content_tests PRIVATE ATLAS_GENERATION_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data")
target_compile_definitions(atlas_ui_content_tests PRIVATE
    ATLAS_UI_DOCUMENT="${CMAKE_CURRENT_SOURCE_DIR}/data/dashboard.xml"
    ATLAS_UI_MODEL="${model_fixture}")
target_link_libraries(atlas_ui_content_tests PRIVATE atlas::ui_content GTest::gtest_main)
atlas_configure_test(atlas_ui_content_tests NO_EXCEPTIONS)
gtest_discover_tests(atlas_ui_content_tests DISCOVERY_MODE PRE_TEST DISCOVERY_TIMEOUT 30
    PROPERTIES LABELS ui-content TIMEOUT 30)

target_sources(atlas_ui_content_tests PRIVATE accessibility_tests.cpp)
target_sources(atlas_ui_content_tests PRIVATE flow_accessibility_tests.cpp)

target_sources(atlas_ui_content_tests PRIVATE drag_authoring_tests.cpp)

target_sources(atlas_ui_content_tests PRIVATE virtual_generation_tests.cpp)
target_sources(atlas_ui_content_tests PRIVATE virtual_generation_focus_tests.cpp)
target_sources(atlas_ui_content_tests PRIVATE virtual_generation_geometry_tests.cpp)
target_sources(atlas_ui_content_tests PRIVATE text_box_tests.cpp rich_text_tests.cpp text_style_tests.cpp)
