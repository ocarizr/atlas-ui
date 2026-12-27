/** @file @brief Positive prepared-content fixture conversions with explicit test failures. */
#pragma once
#include <atlas/ui_content/prepared.hpp>
#include <gtest/gtest.h>

namespace atlas::ui_content::tests
{
/// @brief Reject unexpected decoding failures even when the caller only inspects one field.
inline prepared_view decoded_view(std::span<const std::byte> bytes)
{
    auto view = try_decode_prepared(bytes);
    EXPECT_TRUE(view.has_value());
    return view ? std::move(*view) : prepared_view{};
}

/// @brief Require a fixture whose dependency closure is fully resolvable.
inline prepared_view prepared_fixture(assets::asset_ref source, const construction& options)
{
    auto view = prepare_view(source, options);
    EXPECT_TRUE(view.has_value());
    return view ? std::move(*view) : prepared_view{};
}

/// @brief Report unexpected encoding failures before the fixture consumes the envelope.
inline std::vector<std::byte> encoded_bytes(const prepared_view& source)
{
    auto result = try_encode_prepared(source);
    EXPECT_TRUE(result.has_value());
    return result ? std::move(*result) : std::vector<std::byte>{};
}

/// @brief Encode a complete graph fixture through the same production validation.
inline std::vector<std::byte> encoded_bytes(const prepared_flow& source)
{
    auto result = try_encode_prepared(source);
    EXPECT_TRUE(result.has_value());
    return result ? std::move(*result) : std::vector<std::byte>{};
}

/// @brief Resolve a positive Flow fixture before checking navigation behavior.
inline prepared_flow flow_fixture(assets::asset_ref source, const construction& options)
{
    auto result = prepare_flow(source, options);
    EXPECT_TRUE(result.has_value());
    return result ? std::move(*result) : prepared_flow{};
}
} // namespace atlas::ui_content::tests
