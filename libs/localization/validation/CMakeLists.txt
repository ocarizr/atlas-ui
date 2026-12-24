atlas_exception_free_directory()
add_library(atlas_catalog_validation STATIC validation.cpp fields.cpp)
add_library(atlas::catalog_validation ALIAS atlas_catalog_validation)
target_include_directories(atlas_catalog_validation PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../include> $<INSTALL_INTERFACE:include>)
target_link_libraries(atlas_catalog_validation PUBLIC atlas::result)
atlas_configure_target(atlas_catalog_validation)
set_target_properties(atlas_catalog_validation PROPERTIES EXPORT_NAME catalog_validation)
install(TARGETS atlas_catalog_validation EXPORT atlas_localization_exports ARCHIVE DESTINATION lib)
