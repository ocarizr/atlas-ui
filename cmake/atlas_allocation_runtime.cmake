# Keep this test and benchmark support local even when using a prebuilt jobs library.
if((BUILD_TESTING AND (jobs IN_LIST atlas_requested_components OR memory-integration IN_LIST atlas_requested_components))
   OR (ATLAS_BUILD_BENCHMARKS AND (memory-integration IN_LIST atlas_requested_components
       OR jobs-benchmark IN_LIST atlas_requested_components
       OR jobs-diagnostics IN_LIST atlas_requested_components OR renderer-jobs IN_LIST atlas_requested_components
       OR ui-renderer IN_LIST atlas_requested_components OR ui-images IN_LIST atlas_requested_components
       OR ui-text IN_LIST atlas_requested_components
       OR ui-scripting IN_LIST atlas_requested_components
       OR asset-bundles IN_LIST atlas_requested_components OR application IN_LIST atlas_requested_components
       OR editor-flow IN_LIST atlas_requested_components
       OR accessibility-host IN_LIST atlas_requested_components
       OR ui IN_LIST atlas_requested_components OR ui-content IN_LIST atlas_requested_components)))
    add_subdirectory(benchmarks/allocation_runtime)
endif()

function(atlas_link_allocation_runtime target)
    target_link_libraries(${target} PRIVATE atlas_allocation_runtime)
    # One copy per executable directory, including after a DLL-only rebuild.
    file(RELATIVE_PATH directory "${PROJECT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}")
    string(REPLACE "/" "_" directory "${directory}")
    set(stage "atlas_stage_${directory}_allocator")
    if(NOT TARGET ${stage})
        add_custom_target(${stage}
            COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:${target}>"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "$<TARGET_FILE:atlas_allocation_runtime>" "$<TARGET_FILE_DIR:${target}>"
            DEPENDS atlas_allocation_runtime VERBATIM)
    endif()
    add_dependencies(${target} ${stage})
endfunction()
