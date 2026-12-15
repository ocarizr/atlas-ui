include_guard(GLOBAL)

# The applications register install targets before this module is included.
install(FILES
    "${PROJECT_SOURCE_DIR}/README.md"
    "${PROJECT_SOURCE_DIR}/CONTRIBUTING.md"
    "${PROJECT_SOURCE_DIR}/LICENSE"
    DESTINATION .)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/docs/" DESTINATION docs
    FILES_MATCHING PATTERN "*.md")
configure_file("${PROJECT_SOURCE_DIR}/cmake/package_manifest.xml.in"
    "${PROJECT_BINARY_DIR}/package_manifest.xml" @ONLY)
install(FILES "${PROJECT_BINARY_DIR}/package_manifest.xml" DESTINATION .)

cmake_path(CONVERT "${CMAKE_PREFIX_PATH}" TO_CMAKE_PATH_LIST atlas_vendor_prefixes NORMALIZE)
if(VCPKG_INSTALLED_DIR)
    list(APPEND atlas_vendor_prefixes "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
endif()
set(atlas_runtime_directories)
foreach(prefix IN LISTS atlas_vendor_prefixes)
    list(APPEND atlas_runtime_directories "${prefix}/$<$<CONFIG:Debug>:debug/>bin")
    file(GLOB copyrights "${prefix}/share/*/copyright")
    foreach(copyright IN LISTS copyrights)
        get_filename_component(dependency_directory "${copyright}" DIRECTORY)
        get_filename_component(dependency_name "${dependency_directory}" NAME)
        install(FILES "${copyright}" DESTINATION "licenses/${dependency_name}")
    endforeach()
endforeach()
if(ATLAS_ENABLE_ASAN AND MSVC)
    get_filename_component(atlas_compiler_directory "${CMAKE_CXX_COMPILER}" DIRECTORY)
    list(APPEND atlas_runtime_directories "${atlas_compiler_directory}")
endif()
list(REMOVE_DUPLICATES atlas_runtime_directories)

if(TARGET atlas_game AND ATLAS_BUILD_WINDOWS_INTEGRATION AND NOT ATLAS_ENABLE_ASAN
    AND NOT ATLAS_ENABLE_COVERAGE)
    # A runtime kit is an explicit install. Only advertised configurations can be exported.
    if(ATLAS_SHIPPING_BUILD AND ATLAS_PROFILING STREQUAL "off")
        set(atlas_kit_profile shipping)
        set(atlas_kit_configuration Release)
    elseif(NOT ATLAS_SHIPPING_BUILD AND ATLAS_PROFILING STREQUAL "on")
        set(atlas_kit_profile test)
        set(atlas_kit_configuration Release)
    endif()
    if(NOT ATLAS_SHIPPING_BUILD)
        list(APPEND atlas_kit_configuration Debug)
    endif()
    if(atlas_kit_configuration)
        file(GENERATE OUTPUT "${PROJECT_BINARY_DIR}/runtime_kit/$<CONFIG>/atlas.runtime"
            CONTENT "atlas-runtime-v1\n$<IF:$<CONFIG:Debug>,debug,${atlas_kit_profile}>\n")
        install(TARGETS atlas_game RUNTIME_DEPENDENCY_SET atlas_game_kit
            RUNTIME DESTINATION bin COMPONENT game_runtime CONFIGURATIONS ${atlas_kit_configuration}
            EXCLUDE_FROM_ALL)
        install(RUNTIME_DEPENDENCY_SET atlas_game_kit
            PRE_EXCLUDE_REGEXES "api-ms-.*" "ext-ms-.*"
            POST_EXCLUDE_REGEXES ".*[/\\\\][Ss][Yy][Ss][Tt][Ee][Mm]32[/\\\\].*"
            DIRECTORIES ${atlas_runtime_directories}
            RUNTIME DESTINATION bin COMPONENT game_runtime CONFIGURATIONS ${atlas_kit_configuration}
            EXCLUDE_FROM_ALL)
        install(FILES "$<TARGET_FILE:Microsoft::DXIL>"
            DESTINATION bin COMPONENT game_runtime CONFIGURATIONS ${atlas_kit_configuration}
            EXCLUDE_FROM_ALL)
        if(MSVC AND atlas_kit_profile)
            set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP TRUE)
            include(InstallRequiredSystemLibraries)
            unset(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP)
            if(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS)
                install(FILES ${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS}
                    DESTINATION bin COMPONENT game_runtime CONFIGURATIONS Release EXCLUDE_FROM_ALL)
            endif()
        endif()
        install(FILES "${PROJECT_BINARY_DIR}/runtime_kit/$<CONFIG>/atlas.runtime"
            "${PROJECT_SOURCE_DIR}/LICENSE"
            DESTINATION . COMPONENT game_runtime CONFIGURATIONS ${atlas_kit_configuration}
            EXCLUDE_FROM_ALL)
        foreach(prefix IN LISTS atlas_vendor_prefixes)
            file(GLOB atlas_kit_licenses "${prefix}/share/*/copyright")
            foreach(copyright IN LISTS atlas_kit_licenses)
                get_filename_component(dependency_directory "${copyright}" DIRECTORY)
                get_filename_component(dependency_name "${dependency_directory}" NAME)
                install(FILES "${copyright}" DESTINATION "licenses/${dependency_name}"
                    COMPONENT game_runtime CONFIGURATIONS ${atlas_kit_configuration} EXCLUDE_FROM_ALL)
            endforeach()
        endforeach()
    endif()
endif()

set(CPACK_GENERATOR ZIP)
set(CPACK_PACKAGE_NAME atlas_ui)
set(CPACK_PACKAGE_VENDOR "Atlas UI")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
install(RUNTIME_DEPENDENCY_SET atlas_runtime
    PRE_EXCLUDE_REGEXES "api-ms-.*" "ext-ms-.*"
    POST_EXCLUDE_REGEXES ".*[/\\\\][Ss][Yy][Ss][Tt][Ee][Mm]32[/\\\\].*"
    DIRECTORIES ${atlas_runtime_directories}
    RUNTIME DESTINATION bin)
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Atlas UI application and job-system bootstrap")
set(CPACK_PACKAGE_FILE_NAME "atlas_ui-${PROJECT_VERSION}-windows-x64")
include(CPack)
