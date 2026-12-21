# Compile independently so a broken header or a linker failure cannot satisfy a negative case.
function(atlas_check_rtti case body)
    set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
    set(source "
        #include \"${atlas_rtti_guard}\"
        #include <typeinfo>
        struct base { virtual ~base() = default; virtual int read() const = 0; };
        struct derived final : base { int read() const override { return 42; } };
        ${body}")
    try_compile(compiled SOURCE_FROM_CONTENT "${case}.cpp" "${source}"
        CXX_STANDARD 20 COMPILE_DEFINITIONS ${atlas_cxx_options}
        NO_CACHE OUTPUT_VARIABLE log)
    if(case STREQUAL "control")
        if(NOT compiled)
            message(FATAL_ERROR "RTTI control failed: ${log}")
        endif()
    elseif(compiled OR NOT (log MATCHES "C4541" OR
            log MATCHES "requires -frtti|RTTI data is disabled" OR
            log MATCHES "(cannot use [^\n]+|not permitted) with [^ ]*-fno-rtti"))
        message(FATAL_ERROR "Expected RTTI rejection for ${case}: ${log}")
    endif()
endfunction()

function(atlas_verify_rtti atlas_cxx_options)
    atlas_check_rtti(control [[
        #include <memory>
        template<class T> int dispatch(const T& value) { return value.read(); }
        int control() {
            std::unique_ptr<base> instance = std::make_unique<derived>();
            return dispatch(*instance);
        }
    ]])
    atlas_check_rtti(downcast [[
        derived* downcast(base* value) { return dynamic_cast<derived*>(value); }
    ]])
    atlas_check_rtti(type_query [[
        const std::type_info& query(base& value) { return typeid(value); }
    ]])
endfunction()

atlas_verify_rtti("${atlas_cxx_options}")
if(atlas_test_cxx_options)
    atlas_verify_rtti("${atlas_test_cxx_options}")
endif()
