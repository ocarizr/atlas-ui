atlas_exception_free_directory()
add_executable(atlas_protocol_tests protocol_tests.cpp preview_session_tests.cpp)
target_link_libraries(atlas_protocol_tests PRIVATE atlas::preview_session GTest::gtest_main)
atlas_configure_test(atlas_protocol_tests)
set(stub_smoke "grpc_protocol_tests.creates_the_generated_grpc_client_without_sending_requests")
gtest_discover_tests(atlas_protocol_tests DISCOVERY_MODE PRE_TEST DISCOVERY_TIMEOUT 30
    TEST_FILTER "-${stub_smoke}"
    PROPERTIES LABELS ipc TIMEOUT 15)
gtest_discover_tests(atlas_protocol_tests DISCOVERY_MODE PRE_TEST DISCOVERY_TIMEOUT 30
    TEST_FILTER "${stub_smoke}"
    PROPERTIES LABELS compatibility-ipc TIMEOUT 15)
