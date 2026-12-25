/** @file @brief Compile and execute an XML-generated native factory with no runtime parser call. */
#include <atlas/mvvm_content/document.hpp>
#include <atlas/mvvm_content/prepared.hpp>
#include <bit>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>

namespace atlas::generated
{
/// @brief Native factory generated and compiled from the authored fixture.
std::unique_ptr<mvvm::view_model>
make_fixture(const mvvm::runtime_limits& limits = {},
             std::shared_ptr<std::pmr::memory_resource> memory = {},
             const diagnostics::services& destinations = {});
///< Test declaration for the native function generated from data/hud.xml at build time.
/// @brief Native factory containing a text default beyond the MSVC single-literal limit.
std::unique_ptr<mvvm::view_model>
make_large_fixture(const mvvm::runtime_limits& limits = {},
                   std::shared_ptr<std::pmr::memory_resource> memory = {},
                   const diagnostics::services& destinations = {});
} // namespace atlas::generated

static_assert(std::is_same_v<decltype(atlas::generated::make_fixture()),
                             std::unique_ptr<atlas::mvvm::view_model>>,
              "Generated factories must return transferable model ownership without copying the "
              "mutable facade");

namespace atlas::mvvm_content::tests
{
/// @brief Legal long XML defaults must remain compilable and byte-exact in native factories.
TEST(mvvm_codegen, CompiledFactoryPreservesLongTextDefault)
{
    auto generated = atlas::generated::make_large_fixture();
    EXPECT_EQ(generated->text(generated->description().field("text")), std::string(65536, 'x'));
}

/// @brief Generated and parsed construction share types/defaults and action/event protocols.
TEST(mvvm_codegen, CompiledFactoryMatchesInterpretedModelAndSharesItsSchema)
{
    std::ifstream stream{ATLAS_MVVM_XML_FIXTURE, std::ios::binary};
    ASSERT_TRUE(stream);
    const std::string xml{std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
    const auto source_result = try_parse_xml(xml);
    ASSERT_NE(source_result.value_if(), nullptr);
    const auto& source = *source_result.value_if();
    const auto compiled = mvvm::try_compile(source);
    ASSERT_NE(compiled.value_if(), nullptr);
    mvvm::view_model interpreted{*compiled.value_if()};
    const auto prepared_bytes_result = try_encode_prepared(source);
    ASSERT_NE(prepared_bytes_result.value_if(), nullptr);
    const auto& prepared_bytes = *prepared_bytes_result.value_if();
    const auto decoded_result = try_decode_prepared(prepared_bytes);
    ASSERT_NE(decoded_result.value_if(), nullptr);
    const auto& decoded = *decoded_result.value_if();
    mvvm::view_model prepared{decoded};
    auto generated = atlas::generated::make_fixture();
    std::shared_ptr<mvvm::view_model> another = atlas::generated::make_fixture();
    for (const auto& field : interpreted.description().describe().fields)
    {
        EXPECT_EQ(interpreted.read(interpreted.description().field(field.name)),
                  generated->read(generated->description().field(field.name)));
        EXPECT_EQ(interpreted.read(interpreted.description().field(field.name)),
                  prepared.read(prepared.description().field(field.name)));
    }

    for (auto* model : {&interpreted, &prepared, generated.get()})
    {
        const auto slot = model->description().collection("items");
        const auto view = model->capture(slot);
        ASSERT_EQ(view.size(), 1);
        EXPECT_EQ(view.item(0).key, std::numeric_limits<std::uint64_t>::max());
        EXPECT_EQ(view.integer(view.item(0), model->description().item_field(slot, "count")), 7);
        EXPECT_EQ(view.text(view.item(0), model->description().item_field(slot, "label")), "book");
    }

    EXPECT_EQ(generated->description().identity(), another->description().identity());
    const auto interpreted_xml_result = try_write_xml(interpreted.description().describe());
    ASSERT_NE(interpreted_xml_result.value_if(), nullptr);
    const auto& interpreted_xml = *interpreted_xml_result.value_if();
    const auto prepared_xml_result = try_write_xml(prepared.description().describe());
    ASSERT_NE(prepared_xml_result.value_if(), nullptr);
    const auto& prepared_xml = *prepared_xml_result.value_if();
    EXPECT_EQ(interpreted_xml, prepared_xml);
    const auto negative_zero = generated->number(generated->description().field("negative_zero"));
    ASSERT_TRUE(negative_zero.has_value());
    EXPECT_EQ(std::bit_cast<std::uint64_t>(*negative_zero), std::bit_cast<std::uint64_t>(-0.0));
    generated->begin_frame(1);
    generated->set(generated->description().field("xp"), std::int64_t{11});
    generated->flush();
    EXPECT_EQ(another->integer(another->description().field("xp")), 7);
}

/// @brief A corrupted or foreign prepared version cannot publish a schema.
TEST(mvvm_prepared, RejectsInvalidEnvelope)
{
    const auto bytes_result = try_encode_prepared({"hud"});
    ASSERT_NE(bytes_result.value_if(), nullptr);
    const auto& bytes = *bytes_result.value_if();
    auto corrupted = bytes;
    corrupted.back() ^= std::byte{1};
    const auto damaged = try_decode_prepared(corrupted);
    ASSERT_NE(damaged.error_if(), nullptr);
    const auto* checksum = std::get_if<prepared_error>(damaged.error_if());
    ASSERT_NE(checksum, nullptr);
    EXPECT_EQ(checksum->code, prepared_errc::checksum);
    EXPECT_EQ(damaged.value_if(), nullptr);
    corrupted = bytes;
    corrupted.at(4) = std::byte{255};
    const auto unsupported = try_decode_prepared(corrupted);
    ASSERT_NE(unsupported.error_if(), nullptr);
    const auto* version = std::get_if<prepared_error>(unsupported.error_if());
    ASSERT_NE(version, nullptr);
    EXPECT_EQ(version->code, prepared_errc::version);
    EXPECT_EQ(unsupported.value_if(), nullptr);
}

/// @brief Both encoding and decoding expose semantic failures separately from wire failures.
TEST(mvvm_prepared, RejectsInvalidSchemaBeforeEncoding)
{
    const auto rejected = try_encode_prepared({"bad name"});
    ASSERT_NE(rejected.error_if(), nullptr);
    const auto* failure = std::get_if<mvvm::schema_error>(rejected.error_if());
    ASSERT_NE(failure, nullptr);
    EXPECT_EQ(failure->code, mvvm::schema_errc::identifier);
    EXPECT_EQ(rejected.value_if(), nullptr);
}

/// @brief Source escaping and function identifiers cannot inject executable statements.
TEST(mvvm_codegen, RejectsSourceInjectionThroughFactoryNames)
{
    for (const auto name : {"make_x();evil()", "make__reserved"})
    {
        const auto generated = try_generate_factory_cpp({"hud"}, name);
        ASSERT_NE(generated.error_if(), nullptr);
        EXPECT_EQ(generated.error_if()->code, content_errc::factory_name);
        EXPECT_EQ(generated.value_if(), nullptr);
    }
}
} // namespace atlas::mvvm_content::tests
