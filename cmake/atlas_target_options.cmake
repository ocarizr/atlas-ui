include_guard(GLOBAL)

# Check the final compiler state in every translation unit, including per-source overrides.
set(atlas_rtti_guard "${PROJECT_BINARY_DIR}/atlas_rtti_guard.hpp")
file(CONFIGURE OUTPUT "${atlas_rtti_guard}" CONTENT [[
#if defined(_CPPRTTI) || defined(__GXX_RTTI)
#error Atlas requires RTTI disabled
#endif
#ifdef __clang__
#if __has_feature(cxx_rtti)
#error Atlas requires Clang RTTI disabled
#endif
#endif
]])
if(MSVC)
    set(atlas_cxx_options /W4 /WX /permissive- /utf-8 /GR-)
    set(atlas_force_guard "/FI${atlas_rtti_guard}")
else()
    set(atlas_warnings -Wall -Wextra -Wpedantic -Werror)
    set(atlas_cxx_options ${atlas_warnings} -fno-rtti)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
        # GoogleTest's unconditional std::any printer needs MS STL static type information.
        # Match clang-cl /GR- for these tests while retaining the GNU driver.
        set(atlas_test_cxx_options ${atlas_warnings} -Xclang -fno-rtti-data)
    endif()
    set(atlas_force_guard -include "${atlas_rtti_guard}")
endif()

# Apply only to Atlas-owned compiled targets. Each library must separately
# declare usage requirements for its public headers (including C++20).
function(atlas_configure_target target)
    target_compile_features(${target} PRIVATE cxx_std_20)
    target_compile_options(${target} PRIVATE
        "$<$<COMPILE_LANGUAGE:CXX>:${atlas_cxx_options};${atlas_force_guard}>")
    target_link_libraries(${target} PRIVATE $<BUILD_INTERFACE:atlas::instrumentation>)

    if(ATLAS_ENABLE_MSVC_ANALYSIS)
        target_compile_options(${target} PRIVATE /analyze /analyze:external-)
    endif()
    if(ATLAS_ENABLE_CLANG_TIDY)
        set(tidy_command "${ATLAS_CLANG_TIDY_EXECUTABLE};--config-file=${PROJECT_SOURCE_DIR}/.clang-tidy")
        if(MSVC)
            list(APPEND tidy_command --extra-arg=/EHsc)
        endif()
        set_property(TARGET ${target} PROPERTY CXX_CLANG_TIDY "${tidy_command}")
    endif()
endfunction()

function(atlas_configure_test target)
    if(atlas_test_cxx_options)
        set(atlas_cxx_options ${atlas_test_cxx_options})
    endif()
    atlas_configure_target(${target})
    if(ATLAS_ENABLE_MSVC_ANALYSIS)
        # GoogleTest assertion macros expand constant comparisons at call sites.
        target_compile_options(${target} PRIVATE /wd6326)
    endif()
endfunction()

# The inventory also visits targets that accidentally skipped the common helper.
function(atlas_verify_target_options target)
    get_target_property(options ${target} COMPILE_OPTIONS)
    get_target_property(usage ${target} INTERFACE_COMPILE_OPTIONS)
    set(policy "[/-]GR|(-f(no-)?rtti)|atlas_rtti_guard[.]hpp")
    if(usage MATCHES "${policy}")
        message(FATAL_ERROR "${target} exports an RTTI policy")
    endif()
    if(target STREQUAL "atlas_protocol")
        # protoc and the gRPC plugin own all translation units in this library.
        get_target_property(sources ${target} SOURCES)
        foreach(source IN LISTS sources)
            get_source_file_property(generated "${source}" TARGET_DIRECTORY ${target} GENERATED)
            if(NOT generated)
                message(FATAL_ERROR "${target} requires generated sources: ${source}")
            endif()
        endforeach()
        if(options MATCHES "${policy}")
            message(FATAL_ERROR "Generated IPC must retain its own compiler defaults")
        endif()
    elseif(NOT options MATCHES "(/GR-|-fno-rtti)" OR NOT options MATCHES "atlas_rtti_guard[.]hpp")
        message(FATAL_ERROR "${target} missing private RTTI policy")
    endif()
endfunction()
