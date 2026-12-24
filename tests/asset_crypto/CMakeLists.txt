atlas_exception_free_directory()
add_executable(atlas_asset_crypto_tests bundle_cipher_tests.cpp)
target_link_libraries(atlas_asset_crypto_tests PRIVATE atlas::asset_crypto GTest::gtest_main)
atlas_configure_test(atlas_asset_crypto_tests)
gtest_discover_tests(atlas_asset_crypto_tests DISCOVERY_MODE PRE_TEST DISCOVERY_TIMEOUT 30
    PROPERTIES LABELS asset-crypto TIMEOUT 20)
