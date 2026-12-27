/** @file
 * @brief Checked, bounded YAML settings shared by application composition roots. */
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace atlas::application
{
/// @brief An owned YAML node with unique text keys and no references to the parser.
struct yaml_value
{
    /// @brief A scalar, mapping or sequence, including empty collections.
    enum class kind : std::uint8_t
    {
        text,    ///< Decoded UTF-8 scalar.
        mapping, ///< Keyed values.
        sequence ///< Ordered children.
    };
    kind type = kind::text;            ///< Distinguishes empty maps, lists and strings.
    std::optional<std::string> scalar; ///< Text with decoded escapes.
    std::map<std::string, yaml_value, std::less<>> fields; ///< Mapping entries.
    std::vector<yaml_value> items;                         ///< Sequence entries in source order.

    /// @brief Check the node shape before consuming a mapping.
    [[nodiscard]] bool is_mapping() const noexcept
    {
        return type == kind::mapping;
    }

    /// @brief Check the node shape before consuming a sequence.
    [[nodiscard]] bool is_sequence() const noexcept
    {
        return type == kind::sequence;
    }

    /// @brief Borrow a child or return null for missing keys.
    [[nodiscard]] const yaml_value* find(std::string_view key) const noexcept;

    /// @brief Borrow a scalar field, distinguishing an empty string from a missing key.
    [[nodiscard]] std::optional<std::string_view> text(std::string_view key) const noexcept;
};

/// @brief Read a single bounded document with at most eight levels and 4096 expanded nodes.
[[nodiscard]] std::optional<yaml_value> read_yaml(std::string_view bytes);

/// @brief Protect a UTF-8 scalar against interpretation as YAML syntax or another data type.
[[nodiscard]] std::string quote_yaml(std::string_view text);
} // namespace atlas::application
