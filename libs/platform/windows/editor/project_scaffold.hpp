/** @file @brief Source templates for the standalone loose-asset project. */
#pragma once
#include <string_view>

namespace atlas::editor::project_scaffold
{
/// @brief Engine revision that defines the consumer target and startup entry point.
inline constexpr std::wstring_view engine_revision = L"3a3f1a8713be329c63bdf2d1584bf83aa6a1eb4c";

/// @brief Configure the pinned engine underneath the consumer's build tree.
inline constexpr std::string_view cmake = R"cmake(cmake_minimum_required(VERSION 3.25)

set(atlas_engine "${CMAKE_CURRENT_SOURCE_DIR}/vendor/atlas")
if(NOT EXISTS "${atlas_engine}/CMakeLists.txt")
    message(FATAL_ERROR "Run git submodule update --init from the project root.")
endif()

option(ATLAS_USE_PREPARED_DEPENDENCIES "Use an existing set of pinned dependency products" OFF)
if(NOT ATLAS_USE_PREPARED_DEPENDENCIES)
    set(CMAKE_TOOLCHAIN_FILE "${atlas_engine}/.tools/vcpkg/scripts/buildsystems/vcpkg.cmake"
        CACHE FILEPATH "Pinned vcpkg toolchain")
    set(VCPKG_MANIFEST_DIR "${atlas_engine}" CACHE PATH "Pinned Atlas dependency manifest")
    if(NOT EXISTS "${CMAKE_TOOLCHAIN_FILE}")
        message(FATAL_ERROR "Run vendor/atlas/scripts/bootstrap_dependencies.ps1 before configuring.")
    endif()
endif()

project(atlas_project LANGUAGES CXX)
if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "This starter project requires Windows x64.")
endif()

set(BUILD_TESTING OFF)
set(ATLAS_COMPONENTS game)
set(ATLAS_CONSUMER_MAIN "${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp")
add_subdirectory("${atlas_engine}" atlas)

enable_testing()
add_test(NAME atlas_project.loose_ui COMMAND atlas_project --graphics-smoke-test
         WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
set_tests_properties(atlas_project.loose_ui PROPERTIES TIMEOUT 30)
)cmake";

/// @brief Build and test the Windows x64 consumer using its own build folder.
inline constexpr std::string_view presets = R"json({
  "version": 6,
  "configurePresets": [
    {
      "name": "windows",
      "generator": "Visual Studio 17 2022",
      "architecture": "x64",
      "toolset": "ClangCL",
      "binaryDir": "${sourceDir}/build",
      "cacheVariables": { "VCPKG_TARGET_TRIPLET": "x64-windows" }
    }
  ],
  "buildPresets": [
    { "name": "debug", "configurePreset": "windows", "configuration": "Debug", "targets": ["atlas_project"] }
  ],
  "testPresets": [
    {
      "name": "debug",
      "configurePreset": "windows",
      "configuration": "Debug",
      "output": { "outputOnFailure": true },
      "execution": { "noTestsAction": "error" }
    }
  ]
}
)json";

/// @brief Simple starter UI drawn and streamed from the consumer project.
inline constexpr std::string_view startup = R"xml(<ui version="1">
  <element id="root" panel="canvas">
    <paint fill="true" r="0.06" g="0.09" b="0.13"/>
  </element>
  <element id="panel" parent="root" width="320" height="160">
    <canvas-slot x-anchor-min="0.5" x-anchor-max="0.5" x-offset-min="-160"
                 y-anchor-min="0.5" y-anchor-max="0.5" y-offset-min="-80"/>
    <paint fill="true" r="0.17" g="0.44" b="0.55"/>
    <accessibility role="group" name="Atlas starter panel"/>
  </element>
</ui>
)xml";

/// @brief Setup, build, run, and edit from the consumer repository.
inline constexpr std::string_view readme = R"md(# Atlas UI project

This repository owns a standalone Atlas UI application. Its entry point in
`src/main.cpp` selects the starter UI by its stable ID in `atlas.catalog.xml`.
Open `atlas.project.yaml` in Atlas Editor to edit the UI under `content/ui/`.

## Build and run

Install Git, Python, CMake 3.25 or newer, and Visual Studio 2022 with Desktop
development with C++, the C++ Clang tools for Windows, and a Windows SDK.
Run these commands from the project root.

```powershell
git submodule update --init
python -m pip install -r ./vendor/atlas/scripts/ci/requirements.txt
& ./vendor/atlas/scripts/bootstrap_dependencies.ps1
cmake --preset windows
cmake --build --preset debug
ctest --preset debug
./build/bin/Debug/atlas_project.exe
```

The first dependency setup needs network access. The smoke test uses WARP and
exits after presenting the starter UI. To run from another working directory,
pass `--project <path-to-atlas.project.yaml>`.

Commit the staged project files and engine gitlink together. Use
`project.code-workspace` to open the source tree in VS Code. Commit the
catalog with asset edits so the runtime sees the matching source revision.
)md";
} // namespace atlas::editor::project_scaffold
