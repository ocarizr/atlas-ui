# Resolve the VS generator and the vcpkg prefix before project() loads either toolchain.
set(atlas_msvc "$ENV{ATLAS_MSVC_VERSION}")
set(atlas_sdk "$ENV{ATLAS_WINDOWS_SDK_VERSION}")
string(REGEX REPLACE "[/\\\\]+$" "" atlas_environment_sdk "$ENV{WindowsSDKVersion}")
if(NOT atlas_msvc MATCHES "^14\\.[0-9]+\\.[0-9]+$" OR
   NOT atlas_sdk MATCHES "^10\\.[0-9]+\\.[0-9]+\\.[0-9]+$" OR
   NOT "$ENV{VCToolsVersion}" STREQUAL atlas_msvc OR
   NOT atlas_environment_sdk STREQUAL atlas_sdk OR
   NOT IS_DIRECTORY "$ENV{VCPKG_VISUAL_STUDIO_PATH}")
    message(FATAL_ERROR "Run scripts/initialize_toolchain.ps1 before configuring Atlas Windows presets.")
endif()
set(atlas_windows_toolchain "${atlas_msvc}/${atlas_sdk}")
message(STATUS "Atlas Windows toolchain: MSVC ${atlas_msvc}, Windows SDK ${atlas_sdk}")
if(DEFINED ATLAS_CONFIGURED_WINDOWS_TOOLCHAIN AND
   NOT ATLAS_CONFIGURED_WINDOWS_TOOLCHAIN STREQUAL atlas_windows_toolchain)
    message(FATAL_ERROR "Windows toolchain changed from ${ATLAS_CONFIGURED_WINDOWS_TOOLCHAIN} to ${atlas_windows_toolchain}. Use a fresh build directory.")
endif()
set(ATLAS_CONFIGURED_WINDOWS_TOOLCHAIN "${atlas_windows_toolchain}" CACHE INTERNAL "Configured MSVC and SDK versions")
list(PREPEND VCPKG_OVERLAY_TRIPLETS "${CMAKE_CURRENT_SOURCE_DIR}/dependencies/vcpkg_triplets")

if(CMAKE_GENERATOR STREQUAL "Visual Studio 17 2022")
    file(TO_CMAKE_PATH "$ENV{VCPKG_VISUAL_STUDIO_PATH}" atlas_vs_instance)
    file(TO_CMAKE_PATH "${CMAKE_GENERATOR_INSTANCE}" atlas_generator_instance)
    if(NOT atlas_generator_instance STREQUAL atlas_vs_instance OR
       NOT CMAKE_GENERATOR_TOOLSET STREQUAL "v143,version=${atlas_msvc},host=x64")
        message(FATAL_ERROR "The Visual Studio generator must use the initialized instance and MSVC ${atlas_msvc}. Configure with an Atlas Windows preset in a fresh build directory.")
    endif()
    set(CMAKE_SYSTEM_VERSION "${atlas_sdk}")
endif()

set(VCPKG_INSTALLED_DIR "${CMAKE_BINARY_DIR}/vcpkg_installed" CACHE PATH "vcpkg installation prefix")
get_filename_component(VCPKG_INSTALLED_DIR "${VCPKG_INSTALLED_DIR}" ABSOLUTE BASE_DIR "${CMAKE_BINARY_DIR}")
set(atlas_toolchain_metadata "${VCPKG_INSTALLED_DIR}/atlas-toolchain.txt")
if(ATLAS_USE_PREPARED_DEPENDENCIES OR
   (DEFINED VCPKG_MANIFEST_INSTALL AND NOT VCPKG_MANIFEST_INSTALL) OR
   (DEFINED VCPKG_MANIFEST_MODE AND NOT VCPKG_MANIFEST_MODE))
    set(atlas_vendor_toolchain "missing")
    if(EXISTS "${atlas_toolchain_metadata}")
        file(READ "${atlas_toolchain_metadata}" atlas_vendor_toolchain)
        string(STRIP "${atlas_vendor_toolchain}" atlas_vendor_toolchain)
    endif()
    if(NOT atlas_vendor_toolchain STREQUAL atlas_windows_toolchain)
        message(FATAL_ERROR "Incompatible vcpkg toolchain metadata in ${VCPKG_INSTALLED_DIR}: expected ${atlas_windows_toolchain}, found ${atlas_vendor_toolchain}. Install dependencies with the initialized toolchain.")
    endif()
    set(VCPKG_MANIFEST_INSTALL OFF)
endif()
