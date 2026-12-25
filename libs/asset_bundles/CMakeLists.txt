atlas_exception_free_directory()
add_library(atlas_asset_bundles STATIC src/writer.cpp src/plan.cpp src/protection.cpp)
add_library(atlas::asset_bundles ALIAS atlas_asset_bundles)
target_compile_features(atlas_asset_bundles PUBLIC cxx_std_20)
target_include_directories(atlas_asset_bundles PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)
target_link_libraries(atlas_asset_bundles PUBLIC atlas::result atlas::asset_catalog atlas::asset_crypto
    PRIVATE atlas::ui_content atlas::mvvm_content zstd::libzstd)
atlas_configure_target(atlas_asset_bundles)
atlas_export_library(atlas_asset_bundles asset_bundles asset_bundles)
