option(ATLAS_PROTECT_EXECUTABLES "Apply Windows shipping executable protection during validation" OFF)

set(atlas_flow_panel_sources apps/editor/flow_panel.cpp apps/editor/flow_panel_view.cpp apps/editor/flow_panel_commands.cpp apps/editor/flow_panel_bindings.cpp
    apps/editor/flow_panel_inspector.cpp apps/editor/flow_panel_conditions.cpp apps/editor/flow_panel_events.cpp
    apps/editor/flow_preview.cpp)
set(atlas_workspace_shell_sources apps/editor/workspace_shell.cpp apps/editor/editor_workspace_view.cpp
    apps/editor/accessibility_workspace.cpp apps/editor/accessibility_workspace_view.cpp
    apps/editor/localization_panel.cpp apps/editor/localization_panel_input.cpp
    apps/editor/localization_panel_view.cpp apps/editor/localization_inspector.cpp
    apps/editor/animation_panel.cpp apps/editor/animation_panel_input.cpp
    apps/editor/animation_panel_keys.cpp apps/editor/animation_panel_layout.cpp
    apps/editor/editor_workspace_docks.cpp apps/editor/editor_workspace_commands.cpp
    apps/editor/editor_workspace_layouts.cpp apps/editor/project_prompt.cpp apps/editor/editor_text_field.cpp apps/editor/designer_authoring.cpp
    apps/editor/designer_hierarchy.cpp apps/editor/designer_controls.cpp apps/editor/designer_input.cpp
    apps/editor/panel_input.cpp apps/editor/panel_preview.cpp apps/editor/panel_labels.cpp
    apps/editor/designer_inspector_fields.cpp apps/editor/designer_inspector_view.cpp
    apps/editor/designer_inspector.cpp apps/editor/designer_bindings.cpp apps/editor/designer_widget_library.cpp
    apps/editor/view_model_panel.cpp apps/editor/view_model_declarations.cpp
    apps/editor/view_model_protocols.cpp apps/editor/widget_settings.cpp
    apps/editor/project_settings.cpp apps/editor/project_build_tools.cpp)

# Both editor consumers use the offline build implementation without CLI dispatch.
set(atlas_editor_content_sources tools/cook/cook.cpp tools/package/package.cpp
    tools/content/generation.cpp)

# Cache keys change when the preparation implementation or pinned dependencies change.
if(tools IN_LIST atlas_requested_components OR
        (editor IN_LIST atlas_requested_components AND ATLAS_BUILD_WINDOWS_INTEGRATION))
    file(GLOB_RECURSE atlas_cook_sources CONFIGURE_DEPENDS
        RELATIVE "${PROJECT_SOURCE_DIR}"
        "${PROJECT_SOURCE_DIR}/libs/asset_catalog/*"
        "${PROJECT_SOURCE_DIR}/libs/mvvm/*"
        "${PROJECT_SOURCE_DIR}/libs/mvvm_content/*"
        "${PROJECT_SOURCE_DIR}/libs/scripting/*"
        "${PROJECT_SOURCE_DIR}/libs/ui/*"
        "${PROJECT_SOURCE_DIR}/libs/ui_content/*"
        "${PROJECT_SOURCE_DIR}/libs/ui_mvvm/*"
        "${PROJECT_SOURCE_DIR}/libs/ui_scripting/*"
        "${PROJECT_SOURCE_DIR}/tools/cook/*")
    list(APPEND atlas_cook_sources apps/common/content_build.hpp tools/content/generation.cpp tools/content/generation.hpp
        vcpkg.json vcpkg-configuration.json)
    set(atlas_cook_build_inputs "${PROJECT_VERSION}/${CMAKE_CXX_COMPILER_ID}/${CMAKE_CXX_COMPILER_VERSION}")
    foreach(path IN LISTS atlas_cook_sources)
        set(source "${PROJECT_SOURCE_DIR}/${path}")
        file(SHA256 "${source}" digest)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
        string(APPEND atlas_cook_build_inputs "\n${path}=${digest}")
    endforeach()
    string(SHA256 atlas_cook_build_key "${atlas_cook_build_inputs}")
    set_source_files_properties(tools/cook/incremental.cpp PROPERTIES
        COMPILE_DEFINITIONS "ATLAS_COOK_BUILD_KEY=\"${atlas_cook_build_key}-$<CONFIG>\"")
endif()

function(atlas_enable_incremental_cook target)
    target_sources(${target} PRIVATE tools/cook/incremental.cpp)
    target_link_libraries(${target} PRIVATE OpenSSL::Crypto)
endfunction()

function(atlas_add_application target source output label argument)
    if(NOT label IN_LIST atlas_requested_components)
        return()
    endif()
    cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY "${PROJECT_SOURCE_DIR}")
    add_executable(${target} "${source}")
    target_link_libraries(${target} PRIVATE atlas::application)
    if(label STREQUAL "game" OR label STREQUAL "editor")
        target_sources(${target} PRIVATE apps/common/project_assets.cpp)
        target_link_libraries(${target} PRIVATE atlas::streaming)
    endif()
    if(label STREQUAL "game")
        target_sources(${target} PRIVATE apps/common/renderer_host.cpp apps/common/package_launch.cpp)
        target_include_directories(${target} PRIVATE "${PROJECT_SOURCE_DIR}/apps/common")
        target_link_libraries(${target} PRIVATE atlas::accessibility_host atlas::ui_images atlas::ui_text atlas::ui_renderer atlas::renderer_jobs atlas::renderer_content atlas::render_host atlas::memory atlas::diagnostics atlas::ui_content)
        if(ATLAS_BUILD_WINDOWS_INTEGRATION)
            target_sources(${target} PRIVATE libs/platform/windows/application/game_directory.cpp)
            target_compile_definitions(${target} PRIVATE ATLAS_NATIVE_GAME_PATH WIN32_LEAN_AND_MEAN NOMINMAX)
        endif()
        if(ATLAS_SHIPPING_BUILD)
            target_compile_definitions(${target} PRIVATE ATLAS_SHIPPING_RUNTIME)
        endif()
        file(SIZE "${PROJECT_SOURCE_DIR}/assets/renderer/checker.bmp" atlas_demo_image_size)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
            "${PROJECT_SOURCE_DIR}/assets/renderer/checker.bmp")
        target_compile_definitions(${target} PRIVATE ATLAS_DEMO_IMAGE_SIZE=${atlas_demo_image_size})
    endif()
    if(target STREQUAL "atlas_game")
        if(ATLAS_BUILD_WINDOWS_INTEGRATION)
            target_sources(${target} PRIVATE apps/game/application_icon.rc)
            target_include_directories(${target} PRIVATE "${PROJECT_SOURCE_DIR}/apps/game")
        endif()
        add_custom_target(${target}_content
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${target}>/content"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${PROJECT_SOURCE_DIR}/assets/renderer/checker.bmp" "${PROJECT_SOURCE_DIR}/assets/renderer/quad.hlsl"
                "$<TARGET_FILE_DIR:${target}>/content")
        add_dependencies(${target} ${target}_content)
        install(FILES "${PROJECT_SOURCE_DIR}/assets/renderer/checker.bmp" "${PROJECT_SOURCE_DIR}/assets/renderer/quad.hlsl"
            DESTINATION bin/content)
    elseif(label STREQUAL "editor")
        target_sources(${target} PRIVATE ${atlas_workspace_shell_sources})
        target_sources(${target} PRIVATE apps/editor/editor_theme.cpp apps/editor/theme_yaml.cpp
            apps/editor/project_palette_context.cpp apps/editor/palette_authoring.cpp
            apps/editor/tool_palette.cpp apps/editor/palette_panel.cpp apps/editor/palette_panel_commands.cpp
            apps/editor/theme_panel.cpp apps/editor/theme_storage.cpp apps/editor/panel_theme.cpp
            apps/editor/editor_theme_view.cpp apps/editor/document_generation.cpp apps/editor/generation_inspector.cpp apps/editor/document_colors.cpp apps/editor/color_inspector.cpp
            apps/editor/view_model_document.cpp apps/editor/document_bindings.cpp)
        target_link_libraries(${target} PRIVATE re2::re2)
        target_sources(${target} PRIVATE ${atlas_flow_panel_sources} apps/editor/flow_project.cpp apps/editor/flow_file.cpp apps/editor/document_session.cpp apps/editor/document_animation.cpp apps/editor/document_accessibility.cpp apps/editor/document_drag.cpp apps/editor/document_workspace.cpp
            apps/editor/document_recovery.cpp apps/editor/editor_host.cpp apps/editor/editor_launch.cpp
            apps/editor/editor_project_actions.cpp apps/editor/project_editor.cpp
            apps/editor/asset_repository.cpp apps/editor/asset_transactions.cpp apps/editor/asset_analysis.cpp apps/editor/authored_asset.cpp
            apps/editor/asset_document.cpp apps/editor/asset_panel.cpp apps/editor/asset_panel_commands.cpp
            apps/editor/content_browser.cpp apps/editor/content_browser_commands.cpp apps/editor/content_query.cpp
            apps/editor/material_inspector.cpp apps/editor/material_inspector_commands.cpp apps/editor/material_inspector_view.cpp apps/editor/material_preview.cpp apps/editor/editor_document_images.cpp
            apps/editor/accessibility_inspector.cpp apps/editor/accessibility_fields.cpp apps/editor/editor_accessibility.cpp apps/editor/editor_view.cpp apps/editor/editor_input.cpp apps/editor/editor_graphics.cpp apps/editor/panel_scene.cpp
            apps/editor/panels.cpp apps/editor/tool_registry.cpp apps/editor/tool_panel.cpp apps/editor/editor_commands.cpp)
        target_include_directories(${target} PRIVATE "${PROJECT_SOURCE_DIR}/apps/common"
            "${PROJECT_SOURCE_DIR}/apps/editor")
        target_sources(${target} PRIVATE apps/editor/localization_document.cpp)
        target_link_libraries(${target} PRIVATE atlas::result atlas::accessibility_host atlas::editor_flow atlas::ui_content atlas::mvvm_content atlas::ui_text atlas::ui_images atlas::renderer_jobs atlas::render_host atlas::memory atlas::localization)
        set(editor_assets "${PROJECT_SOURCE_DIR}/assets/editor_tools")
        set(editor_sources "${editor_assets}/commands.xml" "${editor_assets}/commands.lua"
            "${editor_assets}/shell.xml" "${editor_assets}/width.xml")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${editor_sources})
        file(SIZE "${editor_assets}/commands.xml" editor_commands_xml)
        file(SIZE "${editor_assets}/commands.lua" editor_commands_lua)
        file(SIZE "${editor_assets}/shell.xml" editor_shell_xml)
        file(SIZE "${editor_assets}/width.xml" editor_width_xml)
        set(editor_catalog "${PROJECT_BINARY_DIR}/editor_tools/catalog.xml")
        configure_file("${PROJECT_SOURCE_DIR}/apps/editor/tool_catalog.xml.in" "${editor_catalog}" @ONLY)
        add_custom_target(atlas_editor_tools
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${target}>/content/editor_tools"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${editor_sources} "${editor_catalog}"
                "$<TARGET_FILE_DIR:${target}>/content/editor_tools")
        add_dependencies(${target} atlas_editor_tools)
        install(FILES ${editor_sources} "${editor_catalog}" DESTINATION bin/content/editor_tools)
        if(ATLAS_BUILD_WINDOWS_INTEGRATION)
            target_sources(${target} PRIVATE libs/platform/windows/editor/document_file.cpp
                libs/platform/windows/editor/clipboard.cpp
                libs/platform/windows/editor/asset_files.cpp libs/platform/windows/editor/asset_acquisition.cpp
                libs/platform/windows/editor/project_palette_files.cpp
                libs/platform/windows/editor/asset_dialog.cpp libs/platform/windows/editor/project_commands.cpp
                libs/platform/windows/editor/project_location.cpp
                libs/platform/windows/editor/bundle_settings_dialog.cpp
                libs/platform/windows/editor/project_package.cpp
                libs/platform/windows/editor/project_cook.cpp
                libs/platform/windows/editor/project_package_icon.cpp
                apps/common/package_launch.cpp
                ${atlas_editor_content_sources}
                libs/platform/windows/editor/bundle_settings.rc)
            target_include_directories(${target} PRIVATE "${PROJECT_SOURCE_DIR}")
            target_link_libraries(${target} PRIVATE atlas::asset_bundles bcrypt comdlg32 shell32 ole32)
            atlas_enable_incremental_cook(${target})
            target_compile_definitions(${target} PRIVATE ATLAS_NATIVE_PROJECT_PACKAGING WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
        else()
            target_sources(${target} PRIVATE apps/editor/unavailable_file.cpp apps/editor/unavailable_assets.cpp)
        endif()
    endif()
    if(label STREQUAL "game" OR label STREQUAL "editor")
        if(ATLAS_BUILD_WINDOWS_INTEGRATION)
            if(MSVC)
                target_sources(${target} PRIVATE
                    "${PROJECT_SOURCE_DIR}/libs/platform/windows/window/application.manifest")
            endif()
            add_custom_command(TARGET ${target} POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:Microsoft::DXIL>" "$<TARGET_FILE_DIR:${target}>")
            if(NOT target STREQUAL "atlas_project")
                install(FILES "$<TARGET_FILE:Microsoft::DXIL>" DESTINATION bin)
            endif()
        endif()
    endif()
    set_target_properties(${target} PROPERTIES OUTPUT_NAME "${output}")
    atlas_configure_target(${target} NO_EXCEPTIONS)
    if(WIN32 AND MSVC AND (ATLAS_SHIPPING_BUILD OR ATLAS_PROTECT_EXECUTABLES))
        target_compile_definitions(${target} PRIVATE
            "$<$<NOT:$<CONFIG:Debug>>:ATLAS_OBFUSCATE_LITERALS>")
        target_link_options(${target} PRIVATE "$<$<NOT:$<CONFIG:Debug>>:/DEBUG:NONE>")
    endif()
    if(NOT target STREQUAL "atlas_project")
        install(TARGETS ${target} RUNTIME_DEPENDENCY_SET atlas_runtime RUNTIME DESTINATION bin)
    endif()
    if(BUILD_TESTING AND NOT target STREQUAL "atlas_project")
        if(WIN32 AND MSVC AND (ATLAS_SHIPPING_BUILD OR ATLAS_PROTECT_EXECUTABLES))
            add_test(NAME "${output}.shipping_image"
                COMMAND ${CMAKE_COMMAND} "-Dexecutable=$<TARGET_FILE:${target}>" "-Dhost=${label}"
                    -P "${PROJECT_SOURCE_DIR}/tests/game/shipping_image.cmake"
                CONFIGURATIONS Release RelWithDebInfo MinSizeRel)
            set_tests_properties("${output}.shipping_image" PROPERTIES LABELS "${label}" TIMEOUT 15)
        endif()
        add_test(NAME "${output}.entry_point" COMMAND ${target} "${argument}")
        set_tests_properties("${output}.entry_point" PROPERTIES LABELS "${label}" TIMEOUT 15)
        if(ATLAS_BUILD_WINDOWS_INTEGRATION AND (label STREQUAL "game" OR label STREQUAL "editor"))
            add_test(NAME "${output}.graphics_smoke" COMMAND ${target} --graphics-smoke-test)
            set_tests_properties("${output}.graphics_smoke" PROPERTIES LABELS "${label}" TIMEOUT 30)
            if(label STREQUAL "editor")
                # Cold initialization, three presentation intervals and joined teardown stay bounded.
                set_tests_properties("${output}.graphics_smoke" PROPERTIES TIMEOUT 90)
                add_test(NAME "${output}.workspace_shell.graphics_smoke"
                    COMMAND ${target} --workspace-shell --graphics-smoke-test)
                set_tests_properties("${output}.workspace_shell.graphics_smoke" PROPERTIES
                    LABELS "${label}" TIMEOUT 90)
            endif()
        endif()
    endif()
endfunction()

if(ATLAS_CONSUMER_MAIN)
    atlas_add_application(atlas_project "${ATLAS_CONSUMER_MAIN}" atlas_project game --smoke-test)
    set_target_properties(atlas_project PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
        VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
else()
    atlas_add_application(atlas_game apps/game/main.cpp atlas_game game --smoke-test)
endif()
atlas_add_application(atlas_editor apps/editor/main.cpp atlas_editor editor --smoke-test)
atlas_add_application(atlas_cook tools/cook/main.cpp atlas_cook tools --help)
atlas_add_application(atlas_package tools/package/main.cpp atlas_package tools --help)
if(tools IN_LIST atlas_requested_components)
    foreach(target atlas_cook atlas_package)
        target_include_directories(${target} PRIVATE "${PROJECT_SOURCE_DIR}/apps/common")
        target_sources(${target} PRIVATE tools/content/commands.cpp tools/content/generation.cpp)
        target_link_libraries(${target} PRIVATE atlas::asset_bundles atlas::result)
    endforeach()
    target_sources(atlas_cook PRIVATE tools/cook/cook.cpp apps/common/project_assets.cpp)
    target_link_libraries(atlas_cook PRIVATE atlas::streaming atlas::ui_content atlas::mvvm_content)
    atlas_enable_incremental_cook(atlas_cook)
    target_sources(atlas_package PRIVATE tools/package/package.cpp)
    target_link_libraries(atlas_package PRIVATE atlas::streaming)
endif()
if(BUILD_TESTING AND tools IN_LIST atlas_requested_components)
    add_executable(atlas_content_tools_verify tests/content_tools/verify.cpp
        apps/common/project_assets.cpp)
    target_include_directories(atlas_content_tools_verify PRIVATE apps/common)
    target_link_libraries(atlas_content_tools_verify PRIVATE
        atlas::application atlas::streaming atlas::ui_content)
    atlas_configure_target(atlas_content_tools_verify NO_EXCEPTIONS)
    if(TARGET atlas_game AND ATLAS_BUILD_WINDOWS_INTEGRATION)
        set(atlas_tools_game_test "-Dgame=$<TARGET_FILE:atlas_game>")
    endif()
    foreach(scenario IN ITEMS cli runtime)
        add_test(NAME atlas_content_tools.${scenario} COMMAND ${CMAKE_COMMAND}
            "-Dcook=$<TARGET_FILE:atlas_cook>" "-Dpackage=$<TARGET_FILE:atlas_package>"
            "-Dverify=$<TARGET_FILE:atlas_content_tools_verify>"
            ${atlas_tools_game_test}
            -P "${PROJECT_SOURCE_DIR}/tests/content_tools/${scenario}.cmake")
        set_tests_properties(atlas_content_tools.${scenario} PROPERTIES LABELS tools TIMEOUT 30)
    endforeach()
endif()
if(BUILD_TESTING AND game IN_LIST atlas_requested_components)
    add_executable(atlas_game_tests tests/game/frame_tests.cpp)
    target_include_directories(atlas_game_tests PRIVATE apps/common)
    target_link_libraries(atlas_game_tests PRIVATE atlas::render_host atlas::ui_images atlas::ui_text
        atlas::renderer_jobs GTest::gtest_main)
    if(ATLAS_BUILD_WINDOWS_INTEGRATION)
        target_sources(atlas_game_tests PRIVATE tests/platform/windows/game/graphics_tests.cpp
            tests/platform/windows/game/input_presentation_tests.cpp)
        add_custom_command(TARGET atlas_game_tests POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:Microsoft::DXIL>" "$<TARGET_FILE_DIR:atlas_game_tests>")
    endif()
    atlas_configure_test(atlas_game_tests NO_EXCEPTIONS)
    gtest_discover_tests(atlas_game_tests DISCOVERY_MODE PRE_TEST DISCOVERY_TIMEOUT 30
        PROPERTIES LABELS game TIMEOUT 60)
endif()
if(BUILD_TESTING AND editor IN_LIST atlas_requested_components)
    add_executable(atlas_editor_accessibility_walkthrough
        tests/editor/virtual_accessibility_walkthrough.cpp)
    target_link_libraries(atlas_editor_accessibility_walkthrough PRIVATE
        atlas::ui atlas::accessibility_host)
    atlas_configure_target(atlas_editor_accessibility_walkthrough NO_EXCEPTIONS)
    add_executable(atlas_editor_tests "${PROJECT_SOURCE_DIR}/tests/editor/session_tests.cpp"
        tests/editor/graphics_smoke_watchdog_tests.cpp
        apps/editor/editor_theme.cpp apps/editor/theme_yaml.cpp apps/editor/document_generation.cpp apps/editor/generation_inspector.cpp apps/editor/document_colors.cpp apps/editor/authored_asset.cpp tests/editor/theme_tests.cpp tests/editor/generation_tests.cpp
        apps/editor/view_model_document.cpp apps/editor/document_bindings.cpp
        "${PROJECT_SOURCE_DIR}/apps/editor/document_session.cpp"
        "${PROJECT_SOURCE_DIR}/apps/editor/document_animation.cpp"
        "${PROJECT_SOURCE_DIR}/apps/editor/document_accessibility.cpp"
        "${PROJECT_SOURCE_DIR}/tests/editor/accessibility_document_tests.cpp"
        "${PROJECT_SOURCE_DIR}/apps/editor/document_drag.cpp"
        "${PROJECT_SOURCE_DIR}/tests/editor/drag_document_tests.cpp"
        "${PROJECT_SOURCE_DIR}/apps/editor/document_workspace.cpp"
        "${PROJECT_SOURCE_DIR}/apps/editor/document_recovery.cpp"
        "${PROJECT_SOURCE_DIR}/tests/editor/workspace_tests.cpp"
        "${PROJECT_SOURCE_DIR}/tests/editor/flow_value_tests.cpp")
    target_compile_definitions(atlas_editor_tests PRIVATE ATLAS_GENERATION_DATA="${PROJECT_SOURCE_DIR}/tests/ui_content/data")
    target_sources(atlas_editor_tests PRIVATE apps/editor/accessibility_inspector.cpp apps/editor/accessibility_fields.cpp)
    target_sources(atlas_editor_tests PRIVATE tests/editor/project_palette_tests.cpp
        apps/editor/project_palette_context.cpp tests/editor/palette_authoring_tests.cpp
        tests/editor/tool_palette_tests.cpp apps/editor/palette_authoring.cpp apps/editor/tool_palette.cpp)
    target_sources(atlas_editor_tests PRIVATE apps/editor/asset_repository.cpp
        apps/editor/asset_transactions.cpp apps/editor/asset_analysis.cpp apps/editor/asset_document.cpp
        tests/editor/asset_repository_tests.cpp)
    target_include_directories(atlas_editor_tests PRIVATE "${PROJECT_SOURCE_DIR}/apps/editor"
        "${PROJECT_SOURCE_DIR}/apps/common")
    target_sources(atlas_editor_tests PRIVATE apps/editor/content_query.cpp tests/editor/content_query_tests.cpp)
    target_sources(atlas_editor_tests PRIVATE apps/editor/localization_document.cpp tests/editor/localization_workspace_tests.cpp)
    target_link_libraries(atlas_editor_tests PRIVATE atlas::localization)
    target_link_libraries(atlas_editor_tests PRIVATE atlas::result atlas::editor_flow atlas::ui_content atlas::mvvm_content atlas::application atlas::ui_images GTest::gtest_main re2::re2)
    if(ATLAS_BUILD_WINDOWS_INTEGRATION)
        target_sources(atlas_editor_tests PRIVATE ${atlas_flow_panel_sources} ${atlas_workspace_shell_sources}
            tests/editor/designer_authoring_tests.cpp tests/editor/launch_tests.cpp apps/editor/editor_launch.cpp
            tests/platform/windows/editor/workspace_timeline_tests.cpp
            tests/platform/windows/editor/workspace_designer_tests.cpp
            tests/platform/windows/editor/workspace_authoring_tests.cpp
            tests/platform/windows/editor/workspace_navigation_tests.cpp
            tests/platform/windows/editor/workspace_shell_tests.cpp
            tests/platform/windows/editor/workspace_preferences_tests.cpp
            apps/editor/flow_project.cpp apps/editor/flow_file.cpp tests/platform/windows/editor/flow_workspace_tests.cpp tests/platform/windows/editor/flow_preview_tests.cpp tests/platform/windows/editor/flow_recovery_tests.cpp tests/platform/windows/editor/authoring_tests.cpp
            libs/platform/windows/editor/document_file.cpp apps/editor/editor_accessibility.cpp apps/editor/editor_view.cpp apps/editor/editor_input.cpp
            apps/editor/panels.cpp apps/editor/panel_scene.cpp apps/editor/tool_registry.cpp
            apps/editor/tool_panel.cpp apps/editor/editor_commands.cpp tests/platform/windows/editor/tool_tests.cpp
            tests/platform/windows/editor/tool_command_tests.cpp
            tests/platform/windows/editor/recovery_tests.cpp tests/platform/windows/editor/asset_tests.cpp
            tests/platform/windows/editor/import_tests.cpp
            tests/platform/windows/editor/shader_authoring_tests.cpp)
        target_sources(atlas_editor_tests PRIVATE apps/editor/asset_panel.cpp apps/editor/asset_panel_commands.cpp
            apps/editor/material_inspector.cpp apps/editor/material_inspector_commands.cpp apps/editor/material_inspector_view.cpp apps/editor/material_preview.cpp apps/editor/editor_document_images.cpp
            apps/editor/content_browser.cpp apps/editor/content_browser_commands.cpp
            apps/common/project_assets.cpp apps/editor/project_editor.cpp
            libs/platform/windows/editor/asset_files.cpp libs/platform/windows/editor/asset_acquisition.cpp
            libs/platform/windows/editor/project_palette_files.cpp
            libs/platform/windows/editor/asset_dialog.cpp libs/platform/windows/editor/project_commands.cpp
            libs/platform/windows/editor/project_location.cpp)
        target_sources(atlas_editor_tests PRIVATE tests/platform/windows/editor/accessibility_tests.cpp tests/platform/windows/editor/generation_tests.cpp
            tests/platform/windows/editor/localization_workspace_tests.cpp)
        target_sources(atlas_editor_tests PRIVATE tests/platform/windows/editor/project_palette_tests.cpp
            tests/platform/windows/editor/palette_panel_tests.cpp)
        target_sources(atlas_editor_tests PRIVATE tests/platform/windows/editor/project_package_tests.cpp
            libs/platform/windows/editor/project_package.cpp libs/platform/windows/editor/project_cook.cpp
            libs/platform/windows/editor/project_package_icon.cpp
            apps/common/package_launch.cpp ${atlas_editor_content_sources})
        target_include_directories(atlas_editor_tests PRIVATE "${PROJECT_SOURCE_DIR}")
        target_compile_definitions(atlas_editor_tests PRIVATE
            ATLAS_PACKAGE_TEST_ICON="${PROJECT_SOURCE_DIR}/apps/game/application.ico")
        target_link_libraries(atlas_editor_tests PRIVATE atlas::asset_bundles)
        atlas_enable_incremental_cook(atlas_editor_tests)
        target_sources(atlas_editor_tests PRIVATE apps/editor/theme_panel.cpp apps/editor/palette_panel.cpp
            apps/editor/palette_panel_commands.cpp apps/editor/panel_theme.cpp
            apps/editor/editor_theme_view.cpp apps/editor/color_inspector.cpp tests/platform/windows/editor/theme_tests.cpp)
        target_link_libraries(atlas_editor_tests PRIVATE atlas::memory bcrypt comdlg32 shell32 ole32)
        add_dependencies(atlas_editor_tests atlas_editor_tools)
        target_sources(atlas_editor_tests PRIVATE tests/platform/windows/editor/graphics_tests.cpp
            apps/editor/editor_graphics.cpp)
        target_link_libraries(atlas_editor_tests PRIVATE atlas::ui_text atlas::ui_renderer
            atlas::render_host atlas::renderer_jobs)
        add_custom_command(TARGET atlas_editor_tests POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:Microsoft::DXIL>" "$<TARGET_FILE_DIR:atlas_editor_tests>")
        target_compile_definitions(atlas_editor_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
    else()
        target_sources(atlas_editor_tests PRIVATE apps/editor/unavailable_assets.cpp
            tests/editor/unavailable_picker_tests.cpp)
    endif()
    atlas_configure_test(atlas_editor_tests NO_EXCEPTIONS)
    gtest_discover_tests(atlas_editor_tests DISCOVERY_MODE PRE_TEST DISCOVERY_TIMEOUT 30
        PROPERTIES LABELS editor TIMEOUT 30)
endif()
