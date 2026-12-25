/** @file @brief Assert that valid authored fixtures decode before exercising consumers. */
#pragma once
#include <atlas/ui_content/instance.hpp>
#include <atlas/ui_content/material.hpp>
#include <gtest/gtest.h>

namespace atlas::ui_content::tests
{
/// @brief Unwrap an expected successful fixture and report its diagnostic label.
inline document parsed_document(xml_source source)
{
    auto parsed = parse_xml(source);
    EXPECT_TRUE(parsed.has_value()) << source.name;
    return parsed ? std::move(*parsed) : document{};
}

/// @brief Unwrap an expected successful fixture and report its diagnostic label.
inline material_edit parsed_edit(xml_source source)
{
    auto parsed = parse_material_edit_xml(source);
    EXPECT_TRUE(parsed.has_value()) << source.name;
    return parsed ? std::move(*parsed) : material_edit{};
}

/// @brief Unwrap an expected successful fixture and report its diagnostic label.
inline material_document parsed_material(xml_source source)
{
    auto parsed = parse_material_xml(source);
    EXPECT_TRUE(parsed.has_value()) << source.name;
    return parsed ? std::move(*parsed) : material_document{};
}

/// @brief Check the storage boundary before using a known-good document fixture.
inline document loaded_document(assets::asset_ref source, const construction& options)
{
    auto result = load(source, options);
    EXPECT_TRUE(result.has_value()) << assets::format_id(source.id);
    return result ? std::move(*result) : document{};
}
} // namespace atlas::ui_content::tests
