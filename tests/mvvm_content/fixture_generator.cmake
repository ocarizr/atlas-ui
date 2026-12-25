include_guard(GLOBAL)

atlas_mixed_exception_directory()

# The UI content suite can also run with an installed MVVM content kit.
add_executable(atlas_mvvm_fixture_generator "${CMAKE_CURRENT_LIST_DIR}/generate_fixture.cpp")
target_link_libraries(atlas_mvvm_fixture_generator PRIVATE atlas::mvvm_content)
atlas_configure_target(atlas_mvvm_fixture_generator NO_EXCEPTIONS)
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    target_compile_definitions(atlas_mvvm_fixture_generator PRIVATE _HAS_EXCEPTIONS=0)
endif()

function(atlas_generate_model_fixture output input factory)
    add_custom_command(OUTPUT "${output}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated/$<CONFIG>"
        COMMAND $<TARGET_FILE:atlas_mvvm_fixture_generator> "${input}" "${output}" "${factory}"
        DEPENDS atlas_mvvm_fixture_generator "${input}"
        VERBATIM)
endfunction()
