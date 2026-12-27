atlas_exception_free_directory()
find_package(yaml CONFIG REQUIRED)
add_library(atlas_application STATIC src/entry_point.cpp src/project_descriptor.cpp src/project_path.cpp
    src/settings_yaml.cpp src/package_launch.cpp src/bundle_settings.cpp src/bundle_credentials.cpp src/runtime_literal.cpp)
add_library(atlas::application ALIAS atlas_application)
target_include_directories(atlas_application PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)
target_compile_features(atlas_application PUBLIC cxx_std_20)
if(ATLAS_TARGET_PLATFORM STREQUAL "windows" AND ATLAS_BUILD_WINDOWS_INTEGRATION)
    target_sources(atlas_application PRIVATE ../platform/windows/application/bundle_credentials.cpp)
    target_link_libraries(atlas_application PRIVATE advapi32)
    target_compile_definitions(atlas_application PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
else()
    target_sources(atlas_application PRIVATE src/portable_bundle_credentials.cpp)
    if(MSVC)
        target_compile_definitions(atlas_application PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
endif()
target_link_libraries(atlas_application PUBLIC atlas::asset_crypto atlas::asset_catalog
    PRIVATE atlas::memory atlas::jobs_diagnostics atlas::protocol atlas::streaming yaml)
atlas_configure_target(atlas_application)

atlas_export_library(atlas_application application application)
