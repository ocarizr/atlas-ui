include_guard(GLOBAL)
option(ATLAS_REQUIRE_NO_EXCEPTIONS "Reject any configured owned target still requiring unwinding" OFF)

set(atlas_exception_guard "${PROJECT_BINARY_DIR}/atlas_exception_guard.hpp")
file(CONFIGURE OUTPUT "${atlas_exception_guard}" CONTENT [[
#if defined(_CPPUNWIND) || defined(__EXCEPTIONS) || defined(__cpp_exceptions)
#error Atlas requires exceptions disabled
#endif
#ifdef __clang__
#if __has_feature(cxx_exceptions)
#error Atlas requires exceptions disabled for Clang
#endif
#endif
]])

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
    set(atlas_exception_option /EHs-c-)
    set(atlas_exception_include "/FI${atlas_exception_guard}")
    set(atlas_cxx_options /W4 /WX /permissive- /utf-8 /GR-)
    set(atlas_force_guard "/FI${atlas_rtti_guard}")
else()
    set(atlas_exception_option -fno-exceptions)
    set(atlas_exception_include "SHELL:-include \"${atlas_exception_guard}\"")
    set(atlas_warnings -Wall -Wextra -Wpedantic -Werror)
    set(atlas_cxx_options ${atlas_warnings} -fno-rtti)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
        # GoogleTest's unconditional std::any printer needs MS STL static type information.
        # Match clang-cl /GR- for these tests while retaining the GNU driver.
        set(atlas_test_cxx_options ${atlas_warnings} -Xclang -fno-rtti-data)
    endif()
    set(atlas_force_guard -include "${atlas_rtti_guard}")
endif()

# In mixed directories, restore the inherited default only on targets still using it.
# This avoids passing conflicting /EH options to MSVC and clang-cl.
function(atlas_mixed_exception_directory)
    if(MSVC AND CMAKE_CXX_FLAGS MATCHES "(^| )[/-]EHsc( |$)")
        string(REGEX REPLACE "(^| )[/-]EHsc( |$)" " " flags "${CMAKE_CXX_FLAGS}")
        set(CMAKE_CXX_FLAGS "${flags}" PARENT_SCOPE)
        add_compile_options(
            "$<$<AND:$<COMPILE_LANGUAGE:CXX>,$<NOT:$<BOOL:$<TARGET_PROPERTY:ATLAS_NO_EXCEPTIONS>>>>:/EHsc>")
    endif()
endfunction()

# Leaf directories containing only converted targets can drop CMake's inherited MSVC
# default without editing the cache or changing flags in sibling and vendor directories.
function(atlas_exception_free_directory)
    set(atlas_directory_no_exceptions ON PARENT_SCOPE)
    if(MSVC)
        string(REGEX REPLACE "(^| )[/-]EHsc( |$)" " " flags "${CMAKE_CXX_FLAGS}")
        set(CMAKE_CXX_FLAGS "${flags}" PARENT_SCOPE)
    endif()
endfunction()

# Apply only to Atlas-owned compiled targets. Each library must separately
# declare usage requirements for its public headers (including C++20).
function(atlas_configure_target target)
    cmake_parse_arguments(PARSE_ARGV 1 policy "NO_EXCEPTIONS" "" "")
    if(atlas_directory_no_exceptions)
        set(policy_NO_EXCEPTIONS ON)
    endif()
    if(policy_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "${target}: unknown target options ${policy_UNPARSED_ARGUMENTS}")
    endif()
    target_compile_features(${target} PRIVATE cxx_std_20)
    target_compile_options(${target} PRIVATE
        "$<$<COMPILE_LANGUAGE:CXX>:${atlas_cxx_options};${atlas_force_guard}>")
    target_link_libraries(${target} PRIVATE $<BUILD_INTERFACE:atlas::instrumentation>)

    if(policy_NO_EXCEPTIONS)
        set_property(TARGET ${target} PROPERTY ATLAS_NO_EXCEPTIONS ON)
        target_compile_options(${target} PRIVATE
            "$<$<COMPILE_LANGUAGE:CXX>:${atlas_exception_option};${atlas_exception_include}>")
    endif()

    if(ATLAS_ENABLE_MSVC_ANALYSIS)
        target_compile_options(${target} PRIVATE /analyze /analyze:external-)
    endif()
    if(ATLAS_ENABLE_CLANG_TIDY)
        set(tidy_command "${ATLAS_CLANG_TIDY_EXECUTABLE};--config-file=${PROJECT_SOURCE_DIR}/.clang-tidy")
        if(policy_NO_EXCEPTIONS)
            list(APPEND tidy_command "--extra-arg=${atlas_exception_option}")
        elseif(MSVC)
            list(APPEND tidy_command --extra-arg=/EHsc)
        endif()
        set_property(TARGET ${target} PROPERTY CXX_CLANG_TIDY "${tidy_command}")
    endif()
endfunction()

function(atlas_configure_test target)
    if(atlas_test_cxx_options)
        set(atlas_cxx_options ${atlas_test_cxx_options})
    endif()
    atlas_configure_target(${target} ${ARGN})
    get_target_property(disabled ${target} ATLAS_NO_EXCEPTIONS)
    if(disabled AND CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
        # MSVC's ostream templates instantiate exception handlers in GoogleTest messages.
        target_compile_definitions(${target} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:_HAS_EXCEPTIONS=0>")
    endif()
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
    get_target_property(definitions ${target} INTERFACE_COMPILE_DEFINITIONS)
    set(exception_policy "[/-]EH[asc]|-f(no-)?exceptions|atlas_exception_guard[.]hpp|_HAS_EXCEPTIONS")
    if(usage MATCHES "${exception_policy}" OR definitions MATCHES "_HAS_EXCEPTIONS")
        message(FATAL_ERROR "${target} exports an exception policy")
    endif()
    get_target_property(disabled ${target} ATLAS_NO_EXCEPTIONS)
    if(target STREQUAL "atlas_protocol")
        # protoc and the gRPC plugin own all translation units in this library.
        get_target_property(sources ${target} SOURCES)
        foreach(source IN LISTS sources)
            get_source_file_property(generated "${source}" TARGET_DIRECTORY ${target} GENERATED)
            if(NOT generated)
                message(FATAL_ERROR "${target} requires generated sources: ${source}")
            endif()
        endforeach()
        if(options MATCHES "${policy}" OR options MATCHES "${exception_policy}" OR disabled)
            message(FATAL_ERROR "Generated IPC must retain its own compiler defaults")
        endif()
    elseif(NOT options MATCHES "(/GR-|-fno-rtti)" OR NOT options MATCHES "atlas_rtti_guard[.]hpp")
        message(FATAL_ERROR "${target} missing private RTTI policy")
    elseif(disabled)
        if(NOT options MATCHES "${atlas_exception_option}" OR NOT options MATCHES "atlas_exception_guard[.]hpp")
            message(FATAL_ERROR "${target} missing private exception policy")
        endif()
    elseif(ATLAS_REQUIRE_NO_EXCEPTIONS)
        message(FATAL_ERROR "${target} requires exception migration before strict validation")
    endif()
endfunction()
