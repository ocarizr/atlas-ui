/** @file @brief Checked YAML settings over already-loaded bytes. */
#include <atlas/diagnostics/settings.hpp>
#include <yaml.h>

#include <algorithm>
#include <array>
#include <charconv>

namespace atlas::diagnostics
{
namespace
{
/// @brief A document-scoped node view. YAML aliases share nodes within this document.
struct node
{
    yaml_document_t& document; ///< Owned by parse_settings.
    const yaml_node_t* value;  ///< Borrowed node, null only for an empty document.

    /// @brief Use the decoded length so embedded nulls cannot hide invalid suffixes.
    std::optional<std::string_view> scalar() const
    {
        if (!value || value->type != YAML_SCALAR_NODE)
        {
            return std::nullopt;
        }

        const auto& text = value->data.scalar;
        return std::string_view{reinterpret_cast<const char*>(text.value), text.length};
    }

    /// @brief Validate shape, reject duplicate keys, and visit each field exactly once.
    template <typename Visitor> bool mapping(Visitor visit) const
    {
        if (!value || value->type != YAML_MAPPING_NODE)
        {
            return false;
        }

        const auto& pairs = value->data.mapping.pairs;
        for (auto* pair = pairs.start; pair != pairs.top; ++pair)
        {
            const auto key = child(pair->key).scalar();
            if (!key)
            {
                return false;
            }

            for (auto* previous = pairs.start; previous != pair; ++previous)
            {
                if (child(previous->key).scalar() == key)
                {
                    return false;
                }
            }

            if (!visit(*key, child(pair->value)))
            {
                return false;
            }
        }

        return true;
    }

    /// @brief Follow a mapping key or value within its owning document.
    node child(int index) const
    {
        return {document, yaml_document_get_node(&document, index)};
    }
};

/// @brief Preserve yaml-cpp's lower, upper and title case YAML boolean forms.
bool read(node source, bool& result)
{
    const auto value = source.scalar();
    static constexpr std::array yes{"y",    "Y",    "yes", "Yes", "YES", "true",
                                    "True", "TRUE", "on",  "On",  "ON"};
    static constexpr std::array no{"n",     "N",     "no",  "No",  "NO", "false",
                                   "False", "FALSE", "off", "Off", "OFF"};
    if (!value)
    {
        return false;
    }

    result = std::find(yes.begin(), yes.end(), *value) != yes.end();
    return result || std::find(no.begin(), no.end(), *value) != no.end();
}

/// @brief Require an exact unsigned decimal within the target size type.
bool read(node source, std::size_t& result)
{
    const auto value = source.scalar();
    if (!value || value->empty())
    {
        return false;
    }

    const auto* begin = value->data();
    const auto* end = begin + value->size();
    const auto parsed = std::from_chars(begin, end, result);
    return parsed.ec == std::errc{} && parsed.ptr == end;
}

/// @brief Map only supported, case-sensitive logging levels.
bool read(node source, log_level& result)
{
    static constexpr std::array levels{"trace", "debug",    "info", "warning",
                                       "error", "critical", "off"};
    const auto value = source.scalar();
    const auto found = std::find(levels.begin(), levels.end(), value);
    if (found == levels.end())
    {
        return false;
    }

    result = static_cast<log_level>(found - levels.begin());
    return true;
}

/// @brief Parse filtering, rotation and bounded backend settings without opening a sink.
bool read(node source, logging_options& result)
{
    return source.mapping(
               [&](std::string_view key, node field)
               {
                   if (key == "categories")
                   {
                       return field.mapping(
                           [&](std::string_view category, node level)
                           {
                               log_level threshold{};
                               if (category.empty() || category.size() > 256 ||
                                   !read(level, threshold))
                               {
                                   return false;
                               }

                               result.category_levels.emplace_back(category, threshold);
                               return true;
                           });
                   }

                   return (key == "level" && read(field, result.level)) ||
                          (key == "asynchronous" && read(field, result.asynchronous)) ||
                          (key == "queue_capacity" && read(field, result.queue_capacity)) ||
                          (key == "max_categories" && read(field, result.max_categories)) ||
                          (key == "max_message_bytes" && read(field, result.max_message_bytes)) ||
                          (key == "rotation_bytes" && read(field, result.rotation_bytes)) ||
                          (key == "retained_files" && read(field, result.retained_files));
               }) &&
           validate(result);
}

/// @brief Read profiling budgets without creating a capture.
bool read(node source, profiling_options& result)
{
    return source.mapping(
               [&](std::string_view key, node field)
               {
                   return (key == "enabled" && read(field, result.enabled)) ||
                          (key == "max_events" && read(field, result.max_events)) ||
                          (key == "max_string_bytes" && read(field, result.max_string_bytes));
               }) &&
           validate(result);
}

/// @brief Read metrics limits without creating a registry.
bool read(node source, metrics_options& result)
{
    return source.mapping(
               [&](std::string_view key, node field)
               {
                   return (key == "enabled" && read(field, result.enabled)) ||
                          (key == "max_series" && read(field, result.max_series)) ||
                          (key == "max_attributes" && read(field, result.max_attributes)) ||
                          (key == "max_text_bytes" && read(field, result.max_text_bytes));
               }) &&
           validate(result);
}

/// @brief Empty and plain null documents select defaults, as in the earlier configuration API.
bool defaults(node root)
{
    if (!root.value)
    {
        return true;
    }

    const auto value = root.scalar();
    return value && root.value->data.scalar.style == YAML_PLAIN_SCALAR_STYLE &&
           (value->empty() || *value == "~" || *value == "null" || *value == "Null" ||
            *value == "NULL");
}
} // namespace

/// @brief Load the first document and publish options only after complete schema validation.
std::optional<diagnostics_settings> parse_settings(std::string_view yaml, settings_error& error)
{
    error = settings_error::out_of_memory;
    yaml_parser_t parser{};
    if (!yaml_parser_initialize(&parser))
    {
        return std::nullopt;
    }

    const std::unique_ptr<yaml_parser_t, decltype(&yaml_parser_delete)> parser_guard{
        &parser, yaml_parser_delete};
    const auto* bytes = reinterpret_cast<const unsigned char*>(yaml.empty() ? "" : yaml.data());
    yaml_parser_set_input_string(&parser, bytes, yaml.size());
    yaml_document_t document{};
    if (!yaml_parser_load(&parser, &document))
    {
        if (parser.error != YAML_MEMORY_ERROR)
        {
            error = settings_error::malformed_yaml;
        }

        return std::nullopt;
    }

    const std::unique_ptr<yaml_document_t, decltype(&yaml_document_delete)> document_guard{
        &document, yaml_document_delete};
    const node root{document, yaml_document_get_root_node(&document)};
    diagnostics_settings result;
    if (!defaults(root) && !root.mapping(
                               [&](std::string_view key, node field)
                               {
                                   return (key == "logging" && read(field, result.logging)) ||
                                          (key == "profiling" && read(field, result.profiling)) ||
                                          (key == "metrics" && read(field, result.metrics));
                               }))
    {
        error = settings_error::invalid_options;
        return std::nullopt;
    }

    error = settings_error::none;
    return result;
}

/// @brief Convenience overload for callers that need only the presence of valid settings.
std::optional<diagnostics_settings> parse_settings(std::string_view yaml)
{
    settings_error error{};
    return parse_settings(yaml, error);
}
} // namespace atlas::diagnostics
