/** @file @brief Shared exact XML attribute codec for UI authoring data. */
#pragma once
#include <algorithm>
#include <array>
#include <atlas/ui_content/document.hpp>
#include <charconv>
#include <cmath>
#include <pugixml.hpp>
#include <type_traits>

namespace atlas::ui_content::detail
{
/// @brief Read or write a named set of fields and reject undeclared attributes.
class fields
{
  public:
    fields(pugi::xml_node node, bool reading) : node_{node}, reading_{reading}
    {
    } ///< Borrow node.

    /// @brief An absent optional attribute leaves the authored default in place.
    template <class T> void value(const char* name, T& data, bool required = false)
    {
        if (reading_)
        {
            if (const auto attribute = take(name, required))
            {
                data = decode<T>(attribute.value());
            }

            return;
        }

        node_.append_attribute(name).set_value(encode(data).c_str());
    }

    /// @brief Persist a closed enum by stable name in its declared vocabulary.
    template <class Enum, std::size_t N>
    void choice(const char* name, Enum& data, const std::array<const char*, N>& names)
    {
        if (reading_)
        {
            if (const auto attribute = take(name, false))
            {
                const auto found = std::ranges::find(names, std::string_view{attribute.value()});
                if (found == names.end())
                {
                    reject();
                    return;
                }

                data = static_cast<Enum>(found - names.begin());
            }

            return;
        }

        const auto index = static_cast<std::size_t>(data);
        if (index >= names.size())
        {
            reject();
            return;
        }

        node_.append_attribute(name).set_value(names[index]);
    }

    /// @brief Decode a typed persistent ID; the containing attribute fixes its type.
    void reference(const char* name, assets::asset_ref& data, assets::asset_type type);
    /// @brief Decode an optional reference without creating an invalid default ID.
    void reference(const char* name, std::optional<assets::asset_ref>& data,
                   assets::asset_type type);

    /// @brief Leave default or unset values absent, while recording the field on reads.
    template <class T> void optional(const char* name, T& data, bool present)
    {
        if (reading_ || present)
        {
            value(name, data);
        }
    }

    /// @brief Track a known field even when absent.
    [[nodiscard]] pugi::xml_attribute take(const char* name, bool required);

    void reject() noexcept
    {
        valid_ = false;
    } ///< Mark a cross-field constraint violation.

    [[nodiscard]] bool finish() const; ///< Reject unknown and duplicate attributes.

    [[nodiscard]] bool reading() const noexcept
    {
        return reading_;
    } ///< Codec direction.

    [[nodiscard]] pugi::xml_node node() const noexcept
    {
        return node_;
    } ///< Current XML element.

  private:
    /// @brief Decode without coercion, partial consumption, nonfinite values or lossy narrowing.
    template <class T> T decode(std::string_view text)
    {
        if constexpr (std::is_same_v<T, std::string>)
        {
            if (text.size() > 65536 || mvvm::invalid_text_byte(text))
            {
                reject();
                return {};
            }

            return std::string{text};
        }
        else if constexpr (std::is_same_v<T, bool>)
        {
            if (text != "true" && text != "false")
            {
                reject();
                return {};
            }

            return text == "true";
        }
        else
        {
            T result{};
            const auto parsed = std::from_chars(text.data(), text.data() + text.size(), result);
            if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
            {
                reject();
                return {};
            }

            if constexpr (std::is_floating_point_v<T>)
            {
                if (!std::isfinite(result))
                {
                    reject();
                    return {};
                }
            }

            return result;
        }
    }

    /// @brief Emit round-trip numeric precision using locale-independent formatting.
    template <class T> std::string encode(const T& data)
    {
        if constexpr (std::is_same_v<T, std::string>)
        {
            if (data.size() > 65536 || mvvm::invalid_text_byte(data))
            {
                reject();
                return {};
            }

            return data;
        }
        else if constexpr (std::is_same_v<T, bool>)
        {
            return data ? "true" : "false";
        }
        else
        {
            if constexpr (std::is_floating_point_v<T>)
            {
                if (!std::isfinite(data))
                {
                    reject();
                    return {};
                }
            }

            std::array<char, 64> buffer{};
            const auto formatted =
                std::to_chars(buffer.data(), buffer.data() + buffer.size(), data);
            if (formatted.ec != std::errc{})
            {
                reject();
                return {};
            }

            return {buffer.data(), formatted.ptr};
        }
    }

    pugi::xml_node node_; ///< Borrowed XML node.
    bool valid_{true};    ///< Retain the first rejection through the end of the section.
    bool reading_;        ///< Reader or writer.
    std::vector<std::string_view> known_; ///< Names declared by the codec for this node.
};

[[nodiscard]] bool
expect_empty(pugi::xml_node node); ///< Reject content in attribute-only XML nodes.
[[nodiscard]] std::optional<pugi::xml_node>
read_root(pugi::xml_document& xml, std::string_view source,
          std::size_t maximum);        ///< Read one strict UTF-8 XML root.
bool validate(const document& source); ///< Validate document-local identities and references.
bool read_element(
    pugi::xml_node node, element& target,
    const item_context_definition* context = nullptr);           ///< Decode typed element sections.
bool write_element(pugi::xml_node node, const element& source);  ///< Encode one element.
bool read_binding(pugi::xml_node node, element& target);         ///< Decode a descriptor child.
bool write_bindings(pugi::xml_node node, const element& source); ///< Encode ordered descriptors.
} // namespace atlas::ui_content::detail
