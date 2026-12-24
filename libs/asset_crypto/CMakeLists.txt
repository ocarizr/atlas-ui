atlas_exception_free_directory()
add_library(atlas_asset_crypto STATIC src/bundle_cipher.cpp)
add_library(atlas::asset_crypto ALIAS atlas_asset_crypto)
target_compile_features(atlas_asset_crypto PUBLIC cxx_std_20)
target_include_directories(atlas_asset_crypto PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)
target_link_libraries(atlas_asset_crypto PUBLIC atlas::result PRIVATE OpenSSL::Crypto)
atlas_configure_target(atlas_asset_crypto)
atlas_export_library(atlas_asset_crypto asset_crypto asset_crypto)
