/** @file @brief XML/editor factory processing exposes optional diagnostic scopes. */
#include <atlas/mvvm_content/document.hpp>
#include <gtest/gtest.h>
#include <sstream>

namespace atlas::mvvm_content::tests
{
/// @brief Content processing captures CPU scopes without any implicit file/profiler destination.
TEST(mvvm_content, CapturesXmlAndCodegenScopesWhenEnabled)
{
    auto profile = std::make_shared<diagnostics::profiler>();
    const diagnostics::services services{{}, profile};
    const auto definition_result =
        try_parse_xml("<ViewModel version='1' name='model'/>", {}, services);
    ASSERT_NE(definition_result.value_if(), nullptr);
    const auto& definition = *definition_result.value_if();
    const auto serialized_result = try_write_xml(definition, {}, services);
    ASSERT_NE(serialized_result.value_if(), nullptr);
    const auto& serialized = *serialized_result.value_if();
    EXPECT_FALSE(serialized.empty());
    const auto generated = try_generate_factory_cpp(definition, "make_model", {}, services);
    ASSERT_NE(generated.value_if(), nullptr);
    EXPECT_FALSE(generated.value_if()->empty());
    std::ostringstream trace;
    EXPECT_TRUE(profile->write_chrome_trace(trace));
    for (const auto name : {"mvvm.xml.read", "mvvm.xml.write", "mvvm.codegen"})
    {
        EXPECT_EQ(trace.str().find(name) != std::string::npos, diagnostics::instrumentation_enabled)
            << name;
    }

    EXPECT_EQ(profile->statistics().errors, 0);
}
} // namespace atlas::mvvm_content::tests
