add_library(atlas_ui_content STATIC src/xml_document.cpp src/xml_fields.cpp src/xml_bindings.cpp
    src/xml_layout.cpp src/xml_element.cpp src/xml_text_box.cpp src/text_style.cpp src/document_validation.cpp src/document_links.cpp src/storage.cpp
    src/model_sources.cpp src/tree_build.cpp src/routes.cpp src/instance_build.cpp src/instance.cpp
    src/animation.cpp src/animation_document.cpp src/animation_values.cpp src/animation_players.cpp
    src/animation_clock.cpp src/animation_composition.cpp src/animation_states.cpp
    src/material_document.cpp src/material_sources.cpp src/prepared_codec.cpp src/prepared_view.cpp
    src/presentation.cpp src/presentation_xml.cpp src/flow_graph.cpp src/flow_links.cpp src/flow_xml.cpp src/flow_loader.cpp src/flow_navigation.cpp
    src/flow_manager.cpp src/flow_publication.cpp src/flow_history.cpp src/flow_exits.cpp
    src/flow_conditions.cpp src/flow_presentation.cpp src/flow_viewport.cpp src/flow_viewport_input.cpp src/flow_viewport_geometry.cpp
    src/prepared_flow.cpp src/prepared_flow_codec.cpp)
target_sources(atlas_ui_content PRIVATE src/accessibility_content.cpp src/navigation_content.cpp src/navigation_xml.cpp)
add_library(atlas::ui_content ALIAS atlas_ui_content)
target_sources(atlas_ui_content PRIVATE src/generation_session.cpp src/generation_context.cpp src/generation_publication.cpp)
target_sources(atlas_ui_content PRIVATE src/generation_staging.cpp)
target_sources(atlas_ui_content PRIVATE src/generation_xml.cpp src/generation_validation.cpp)
target_sources(atlas_ui_content PRIVATE src/generation_runtime.cpp src/generation_compiler.cpp
    src/generation_entry.cpp src/generation_local_models.cpp src/instance_generation.cpp)
target_sources(atlas_ui_content PRIVATE src/palette_xml.cpp src/palette_prepared.cpp src/palette_storage.cpp src/instance_palette.cpp)
target_sources(atlas_ui_content PRIVATE src/xml_grid.cpp src/grid_validation.cpp)
target_compile_features(atlas_ui_content PUBLIC cxx_std_20)
target_include_directories(atlas_ui_content PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)
target_link_libraries(atlas_ui_content PUBLIC atlas::streaming atlas::ui_mvvm atlas::ui_scripting atlas::result
    PRIVATE atlas::mvvm_content pugixml::pugixml)
atlas_configure_target(atlas_ui_content NO_EXCEPTIONS)
atlas_export_library(atlas_ui_content ui_content ui_content)

target_sources(atlas_ui_content PRIVATE src/drag_content.cpp)

target_sources(atlas_ui_content PRIVATE src/flow_accessibility.cpp)

target_sources(atlas_ui_content PRIVATE src/generation_virtual_geometry.cpp src/generation_virtual_layout.cpp src/generation_virtual_navigation.cpp src/generation_virtual_viewport.cpp)
