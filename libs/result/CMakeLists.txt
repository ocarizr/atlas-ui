add_library(atlas_result INTERFACE)
add_library(atlas::result ALIAS atlas_result)
target_include_directories(atlas_result INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)
target_compile_features(atlas_result INTERFACE cxx_std_20)
atlas_export_library(atlas_result result result)
