# Windows resolves replacement operators per module. Keep the default operators here,
# separate from each executable's census, so the CRT retains its allocation contracts.
atlas_exception_free_directory()
add_library(atlas_allocation_runtime SHARED allocation_runtime.cpp)
target_include_directories(atlas_allocation_runtime PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
set_target_properties(atlas_allocation_runtime PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
atlas_configure_target(atlas_allocation_runtime)
