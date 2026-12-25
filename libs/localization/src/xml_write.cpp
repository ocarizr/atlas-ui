/** @file @brief Checked serialization of complete validated localization catalogs. */
#include "state.hpp"
#include <algorithm>
#include <pugixml.hpp>

namespace atlas::localization
{
namespace
{
/// @brief Reject invalid XML 1.0 characters before constructing output.
bool admissible(const std::string& value)
{
    return std::ranges::none_of(value,
                                [](unsigned char byte)
                                {
                                    return byte < 32 && byte != '\t' && byte != '\n' &&
                                           byte != '\r';
                                }) &&
           value.find("\xef\xbf\xbe") == value.npos && value.find("\xef\xbf\xbf") == value.npos;
}

/// @brief Only append complete fragments within the wire budget.
struct bounded_output final : pugi::xml_writer
{
    std::string bytes; ///< Owned output bytes.
    bool full = false; ///< At least one fragment would exceed the byte budget.

    /// @brief A failed write prevents all further accumulation.
    void write(const void* data, std::size_t size) override
    {
        constexpr auto limit = std::size_t{8} * 1024 * 1024;
        if (full || size > limit - bytes.size())
        {
            full = true;
            return;
        }

        bytes.append(static_cast<const char*>(data), size);
    }
};

/// @brief Verify characters separately from XML allocator errors.
bool admissible(const message& entry)
{
    if (!admissible(entry.key) || (entry.text && !admissible(*entry.text)))
    {
        return false;
    }

    return std::ranges::all_of(entry.forms,
                               [](const auto& form)
                               {
                                   return !form || admissible(*form);
                               });
}

/// @brief Preserve literals, empty values and every supplied cardinal form.
bool write_message(pugi::xml_node parent, const message& entry)
{
    auto node = parent.append_child(entry.text ? "string" : "plural");
    if (!node.append_attribute("key").set_value(entry.key.c_str()))
    {
        return false;
    }

    if (entry.text)
    {
        return node.text().set(entry.text->c_str());
    }

    constexpr std::array categories{"zero", "one", "two", "few", "many", "other"};
    for (std::size_t i = 0; i < entry.forms.size(); ++i)
    {
        if (const auto& value = entry.forms[i])
        {
            auto form = node.append_child("form");
            if (!form.append_attribute("category").set_value(categories[i]) ||
                !form.text().set(value->c_str()))
            {
                return false;
            }
        }
    }

    return true;
}
} // namespace

/// @brief Preserve missing entries, empty text, locale direction and every authored form.
catalog_result<std::string> write_xml(definition source) noexcept
{
    /// @brief Serialized XML or a source diagnostic.
    using encoded = catalog_result<std::string>;
    std::vector<validation_slot> scratch;
    const auto checked = detail::canonicalize(source, scratch);
    if (const auto* error = checked.error_if())
    {
        return encoded::failure(*error);
    }

    constexpr catalog_error failed{catalog_errc::serialization, catalog_operation::serialize};
    pugi::xml_document xml;
    auto root = xml.append_child("localization");
    if (!root.append_attribute("fallback").set_value(source.fallback.c_str()))
    {
        return encoded::failure(failed);
    }

    for (const auto& table : source.languages)
    {
        auto language_node = root.append_child("language");
        if (!language_node.append_attribute("tag").set_value(table.tag.c_str()) ||
            !language_node.append_attribute("direction")
                 .set_value(table.direction == text_direction::right_to_left ? "rtl" : "ltr"))
        {
            return encoded::failure(failed);
        }

        for (const auto& entry : table.messages)
        {
            if (!admissible(entry))
            {
                return encoded::failure(
                    catalog_error{catalog_errc::xml_character, catalog_operation::serialize});
            }

            if (!write_message(language_node, entry))
            {
                return encoded::failure(failed);
            }
        }
    }

    bounded_output output;
    xml.save(output, "  ", pugi::format_default, pugi::encoding_utf8);
    if (output.full)
    {
        return encoded::failure(
            catalog_error{catalog_errc::output_limit, catalog_operation::serialize});
    }

    return encoded::success(std::move(output.bytes));
}
} // namespace atlas::localization
