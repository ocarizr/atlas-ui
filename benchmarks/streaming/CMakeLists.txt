atlas_exception_free_directory()
add_executable(atlas_streaming_file_read_study
    ${PROJECT_SOURCE_DIR}/tests/platform/windows/streaming/file_read_study.cpp)
target_link_libraries(atlas_streaming_file_read_study PRIVATE atlas::streaming)
target_include_directories(atlas_streaming_file_read_study PRIVATE
    ${PROJECT_SOURCE_DIR}/libs/streaming/src
    ${PROJECT_SOURCE_DIR}/libs/platform/windows/streaming)
target_compile_definitions(atlas_streaming_file_read_study PRIVATE
    WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
atlas_configure_target(atlas_streaming_file_read_study)

if(BUILD_TESTING)
    add_test(NAME streaming_file_read_study_smoke COMMAND atlas_streaming_file_read_study --smoke)
    set_tests_properties(streaming_file_read_study_smoke PROPERTIES LABELS streaming TIMEOUT 20)
endif()
