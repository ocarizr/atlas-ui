/** @file @brief Prepared wire failures never publish a partially decoded ViewModel. */
#include <atlas/mvvm_content/detail/prepared_wire.hpp>
#include <atlas/mvvm_content/prepared.hpp>
#include <gtest/gtest.h>

namespace atlas::mvvm_content::tests
{
namespace
{
/// @brief Rebuild a valid envelope to exercise the payload reader independently of integrity.
detail::prepared_bytes wrap(std::span<const std::byte> payload)
{
    detail::binary<false> writer;
    writer.output.assign(payload.begin(), payload.end());
    return detail::try_seal_prepared(
        writer, {std::byte{'A'}, std::byte{'V'}, std::byte{'M'}, std::byte{'P'}}, 1);
}
} // namespace

/// @brief Every prefix is invalid both as a complete file and as a freshly sealed partial body.
TEST(prepared_reader, truncation_never_publishes_a_prefix)
{
    const auto bytes_result = try_encode_prepared(
        {"Panel",
         {{"active", true}, {"count", std::int64_t{2}}, {"name", std::string{"test"}}},
         {{"open", {{"id", mvvm::value_type::integer}}}}});
    ASSERT_NE(bytes_result.value_if(), nullptr);
    const auto& bytes = *bytes_result.value_if();
    const auto input = std::span{bytes};
    for (std::size_t i = 0; i < bytes.size(); ++i)
    {
        SCOPED_TRACE(i);
        const auto incomplete = try_read_prepared(input.first(i));
        ASSERT_NE(incomplete.error_if(), nullptr);
        EXPECT_EQ(incomplete.value_if(), nullptr);
        EXPECT_LE(incomplete.error_if()->offset, i);
        if (i >= detail::prepared_header_size)
        {
            const auto resealed = wrap(input.first(i).subspan(detail::prepared_header_size));
            ASSERT_NE(resealed.value_if(), nullptr);
            const auto partial = try_read_prepared(*resealed.value_if());
            ASSERT_NE(partial.error_if(), nullptr);
            EXPECT_EQ(partial.value_if(), nullptr);
            EXPECT_LE(partial.error_if()->offset, i);
        }
    }

    const auto intact = try_read_prepared(bytes);
    ASSERT_NE(intact.value_if(), nullptr);
    EXPECT_EQ(intact.value_if()->fields.size(), 3U);
    EXPECT_EQ(intact.value_if()->actions.size(), 1U);
}

/// @brief The first bad field and its wire limit survive all later codec operations.
TEST(prepared_reader, reports_first_error_with_absolute_byte_and_limit)
{
    const auto bytes_result = try_encode_prepared({"A", {{"B", true}}});
    ASSERT_NE(bytes_result.value_if(), nullptr);
    const auto& bytes = *bytes_result.value_if();
    auto payload =
        std::vector<std::byte>{bytes.begin() + detail::prepared_header_size, bytes.end()};
    payload[4] = std::byte{0xff};
    payload[5] = std::byte{0xff};
    const auto bad_text_wire = wrap(payload);
    ASSERT_NE(bad_text_wire.value_if(), nullptr);
    const auto bad_text = try_read_prepared(*bad_text_wire.value_if());
    ASSERT_NE(bad_text.error_if(), nullptr);
    EXPECT_EQ(bad_text.error_if()->code, prepared_errc::invalid_text);
    EXPECT_EQ(bad_text.error_if()->offset, detail::prepared_header_size + 4);
    payload[4] = std::byte{'A'};
    payload[6] = std::byte{0xff};
    const auto count_wire = wrap(payload);
    ASSERT_NE(count_wire.value_if(), nullptr);
    const auto count = try_read_prepared(*count_wire.value_if());
    ASSERT_NE(count.error_if(), nullptr);
    EXPECT_EQ(count.error_if()->code, prepared_errc::count_limit);
    EXPECT_EQ(count.error_if()->offset, detail::prepared_header_size + 5);
    EXPECT_EQ(count.error_if()->limit, 4096U);
}

/// @brief A failed writer never turns a valid prefix into a checksummed document.
TEST(prepared_reader, refuses_to_seal_a_partial_definition)
{
    detail::binary<false> writer;
    std::string valid = "panel";
    writer.field(valid);
    std::string excessive(65537, 'x');
    writer.field(excessive);
    const auto size = writer.output.size();
    writer.field(valid);
    const auto sealed = detail::try_seal_prepared(writer, {}, 1);
    ASSERT_NE(sealed.error_if(), nullptr);
    EXPECT_EQ(sealed.error_if()->code, prepared_errc::count_limit);
    EXPECT_EQ(sealed.error_if()->limit, 65536U);
    EXPECT_EQ(writer.output.size(), size);
    EXPECT_EQ(sealed.value_if(), nullptr);
}

/// @brief A checksum failure is distinct from a malformed typed payload or trailing bytes.
TEST(prepared_reader, rejects_corruption_and_noncanonical_fields)
{
    auto bytes_result = try_encode_prepared({"A", {{"B", true}}});
    ASSERT_NE(bytes_result.value_if(), nullptr);
    auto& bytes = *bytes_result.value_if();
    bytes.back() ^= std::byte{1};
    const auto damaged = try_read_prepared(bytes);
    ASSERT_NE(damaged.error_if(), nullptr);
    EXPECT_EQ(damaged.error_if()->code, prepared_errc::checksum);
    bytes.back() ^= std::byte{1};
    auto payload =
        std::vector<std::byte>{bytes.begin() + detail::prepared_header_size, bytes.end()};
    payload[15] = std::byte{2};
    const auto invalid_wire = wrap(payload);
    ASSERT_NE(invalid_wire.value_if(), nullptr);
    const auto invalid = try_read_prepared(*invalid_wire.value_if());
    ASSERT_NE(invalid.error_if(), nullptr);
    EXPECT_EQ(invalid.error_if()->code, prepared_errc::invalid_boolean);
    EXPECT_EQ(invalid.error_if()->offset, detail::prepared_header_size + 15);
    payload[15] = std::byte{1};
    payload.push_back(std::byte{});
    const auto extra_wire = wrap(payload);
    ASSERT_NE(extra_wire.value_if(), nullptr);
    const auto extra = try_read_prepared(*extra_wire.value_if());
    ASSERT_NE(extra.error_if(), nullptr);
    EXPECT_EQ(extra.error_if()->code, prepared_errc::trailing);
    EXPECT_EQ(extra.error_if()->offset, bytes.size());
}
} // namespace atlas::mvvm_content::tests
