add_executable(atlas_asset_bundles_tests writer_tests.cpp encryption_tests.cpp)
target_link_libraries(atlas_asset_bundles_tests PRIVATE atlas::asset_bundles atlas::ui_content atlas::streaming GTest::gtest_main)
atlas_configure_test(atlas_asset_bundles_tests NO_EXCEPTIONS)
gtest_discover_tests(atlas_asset_bundles_tests NO_PRETTY_VALUES DISCOVERY_MODE PRE_TEST DISCOVERY_TIMEOUT 30
    PROPERTIES LABELS asset-bundles TIMEOUT 20)
