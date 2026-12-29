/** @file @brief Resolve project defaults while retaining authored override intent. */
#include <algorithm>
#include <atlas/ui_content/text_style.hpp>

namespace atlas::ui_content
{
namespace
{
/// @brief Name the override bits used by the property visitor.
using binding = text_style_binding;

/// @brief Compare and copy the same set of independently inheritable properties.
template <class Style, class Visit>
void properties(Style& base, const ui::text_box_style& local, const Visit& visit)
{
    visit(binding::family, base.family, local.family);
    visit(binding::fallback, base.fallback, local.fallback);
    visit(binding::size, base.size, local.size);
    visit(binding::weight, base.weight, local.weight);
    visit(binding::italic, base.italic, local.italic);
    visit(binding::underline, base.underline, local.underline);
    visit(binding::strike, base.strike, local.strike);
    visit(binding::red, base.color[0], local.color[0]);
    visit(binding::green, base.color[1], local.color[1]);
    visit(binding::blue, base.color[2], local.color[2]);
    visit(binding::alpha, base.color[3], local.color[3]);
    visit(binding::alignment, base.alignment, local.alignment);
}

/// @brief Apply explicit channels independently, including false and zero.
ui::text_box_style merge(ui::text_box_style base, const ui::text_box_style& local,
                         std::uint32_t mask)
{
    properties(base, local,
               [mask](auto bit, auto& target, const auto& value)
               {
                   if (mask & bit)
                   {
                       target = value;
                   }
               });
    return base;
}

/// @brief Existing unbound rich fields store complete inline values.
std::uint32_t differences(const ui::text_box_style& base, const ui::text_box_style& local)
{
    std::uint32_t mask = 0;
    properties(base, local,
               [&](auto bit, const auto& original, const auto& value)
               {
                   if (original != value)
                   {
                       mask |= bit;
                   }
               });
    return mask & binding::inline_mask;
}
} // namespace

/// @brief Check typed identity and require one valid mask per authored range.
bool valid_text_binding(const text_box_definition& box)
{
    if (!box.preset)
    {
        return true;
    }

    const auto& link = *box.preset;
    const auto& rich = box.options.rich;
    return link.source.type == assets::asset_type::text_style &&
           assets::try_format_id(link.source.id).has_value() && link.field <= binding::all &&
           link.runs.size() == (rich ? rich->runs.size() : 0) &&
           link.paragraphs.size() == (rich ? rich->paragraphs.size() : 0) &&
           std::ranges::all_of(link.runs,
                               [](auto bits)
                               {
                                   return bits <= binding::inline_mask;
                               }) &&
           std::ranges::all_of(link.paragraphs,
                               [](auto bits)
                               {
                                   return !bits || bits == binding::alignment;
                               });
}

/// @brief Validate the display name and field defaults before capturing them.
std::optional<text_style_preset> create_text_style(std::string name,
                                                   const ui::text_box_style& style)
{
    if (name.find_first_not_of(" \t\r\n") == name.npos || !mvvm::validate_text(name, 256) ||
        !ui::valid_text_box({.style = style}))
    {
        return {};
    }

    return text_style_preset{std::move(name), style};
}

/// @brief Leave the existing preset intact when validation fails.
bool update_text_style(text_style_preset& preset, const ui::text_box_style& style)
{
    if (!create_text_style(preset.name, style))
    {
        return false;
    }

    preset.style = style;
    return true;
}

/// @brief Preserve existing rich overrides or derive them from a literal field.
bool apply_text_style(text_box_definition& box, assets::asset_ref source, std::uint32_t local)
{
    if (source.type != assets::asset_type::text_style ||
        !assets::try_format_id(source.id).has_value() || local > binding::all ||
        !valid_text_binding(box) || !ui::valid_text_box(box.options))
    {
        return false;
    }

    if (box.preset)
    {
        box.preset->source = source;
        box.preset->field = local;
        return true;
    }

    binding link{source, local};
    if (const auto& rich = box.options.rich)
    {
        for (const auto& run : rich->runs)
        {
            link.runs.push_back(differences(box.options.style, run.style));
        }

        for (const auto& paragraph : rich->paragraphs)
        {
            link.paragraphs.push_back(
                paragraph.alignment == box.options.style.alignment ? 0U : binding::alignment);
        }
    }

    box.preset = std::move(link);
    return true;
}

/// @brief Overlay field and range values on a private copy for composition.
std::optional<ui::text_box_options> resolve_text_style(const text_box_definition& box,
                                                       const text_style_preset& preset)
{
    if (!box.preset || !valid_text_binding(box) || !create_text_style(preset.name, preset.style))
    {
        return {};
    }

    const auto& link = *box.preset;
    auto options = box.options;
    options.style = merge(preset.style, options.style, link.field);
    if (auto& rich = options.rich)
    {
        for (std::size_t i = 0; i < rich->runs.size(); ++i)
        {
            auto& style = rich->runs[i].style;
            style = merge(options.style, style, link.runs[i]);
        }

        for (std::size_t i = 0; i < rich->paragraphs.size(); ++i)
        {
            if (!link.paragraphs[i])
            {
                rich->paragraphs[i].alignment = options.style.alignment;
            }
        }
    }

    if (!ui::valid_text_box(options))
    {
        return {};
    }

    return options;
}

/// @brief Clear the reference only after materializing a valid appearance.
bool detach_text_style(text_box_definition& box, const text_style_preset& preset)
{
    auto resolved = resolve_text_style(box, preset);
    if (!resolved)
    {
        return false;
    }

    box.options = std::move(*resolved);
    box.preset.reset();
    return true;
}
} // namespace atlas::ui_content
