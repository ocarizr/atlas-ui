/** @file @brief Resolve material assets exclusively through the typed storage boundary. */
#include "material_sources.hpp"
#include "document_validation.hpp"
#include "material_validation.hpp"
#include "storage.hpp"
#include <atlas/diagnostics/services.hpp>
#include <atomic>

namespace atlas::ui_content::detail
{
namespace
{
/// @brief Match the generic shader source ABI limit.
constexpr std::size_t max_shader_bytes = std::size_t{1024} * 1024;
constexpr std::size_t max_retained_shader_bytes = 16 * max_shader_bytes; ///< Candidate budget.

/// @brief A replacement candidate cannot reuse a key still present in an earlier frame.
std::uint64_t next_shader_key()
{
    static std::atomic<std::uint64_t> next{1};
    auto key = next.load(std::memory_order_relaxed);
    while (key != std::numeric_limits<std::uint64_t>::max())
    {
        if (next.compare_exchange_weak(key, key + 1, std::memory_order_relaxed))
        {
            return key;
        }
    }

    return 0;
}
} // namespace

/// @brief Prepared construction has the same bounded, typed inputs as the XML path.
material_sources::material_sources(const construction& options) : options_{options}
{
    if (options.materials.size() > max_elements)
    {
        valid_ = false;
        return;
    }

    for (const auto& entry : options.materials)
    {
        if (entry.source.type != assets::asset_type::material || !entry.revision || !entry.value ||
            !prepared_.emplace(entry.source, entry).second)
        {
            valid_ = false;
            return;
        }
    }
}

/// @brief Record each dependency once and refuse closed or unrelated mounts.
bool material_sources::depend_on(assets::asset_ref source)
{
    if (!dependencies.contains(source))
    {
        const auto metadata = options_.storage.try_metadata(source);
        if (!metadata.has_value())
        {
            return false;
        }

        const auto stamp = metadata.value_if()->stamp;
        if (!options_.storage.accepts(stamp))
        {
            return false;
        }

        dependencies.emplace(source, stamp);
    }

    return true;
}

/// @brief Match the mounted revision before accepting a prepared XML replacement.
const material_document* material_sources::load(assets::asset_ref source)
{
    if (const auto loaded = descriptors_.find(source); loaded != descriptors_.end())
    {
        return &loaded->second;
    }

    if (!depend_on(source))
    {
        return nullptr;
    }

    const auto metadata = options_.storage.try_describe(source);
    if (!metadata.has_value())
    {
        return nullptr;
    }

    const auto& info = *metadata.value_if();
    if (const auto entry = prepared_.find(source); entry != prepared_.end())
    {
        if (entry->second.revision != info.revision)
        {
            return nullptr;
        }

        if (!validate_material_document(*entry->second.value))
        {
            return nullptr;
        }

        return &descriptors_.emplace(source, *entry->second.value).first->second;
    }

    const auto bytes = acquire(info, max_material_bytes, options_);
    if (!bytes)
    {
        return nullptr;
    }

    auto value = parse_material_xml({*bytes, assets::format_id(source.id)}, options_.diagnostics);
    if (!value)
    {
        return nullptr;
    }

    return &descriptors_.emplace(source, std::move(*value)).first->second;
}

/// @brief Collect bounded source bytes for later native reflection on the render coordinator.
const material_sources::shader_binding* material_sources::shader(assets::asset_ref source,
                                                                 ui::material_kind kind)
{
    const auto pair = std::pair{source, kind};
    if (const auto found = shader_keys_.find(pair); found != shader_keys_.end())
    {
        return &found->second;
    }

    if (!depend_on(source))
    {
        return nullptr;
    }

    const auto metadata = options_.storage.try_describe(source);
    if (!metadata.has_value())
    {
        return nullptr;
    }

    const auto& info = *metadata.value_if();
    const auto maximum = std::min(max_shader_bytes, max_retained_shader_bytes - shader_bytes_);
    auto bytes = acquire(info, maximum, options_);
    if (!bytes)
    {
        return nullptr;
    }

    auto& hlsl = *bytes;
    if (hlsl.starts_with("\xef\xbb\xbf"))
    {
        hlsl.erase(0, 3);
    }

    if (hlsl.empty() || mvvm::invalid_text_byte(hlsl))
    {
        return nullptr;
    }

    shader_bytes_ += hlsl.size();
    const auto key = next_shader_key();
    if (!key)
    {
        return nullptr;
    }

    shaders.push_back({key, kind, hlsl});
    return &shader_keys_
                .emplace(pair,
                         shader_binding{key, std::make_shared<const std::string>(std::move(hlsl))})
                .first->second;
}

/// @brief Inherit from a single template before publishing an independent per-element copy.
const resolved_material* material_sources::resolve(assets::asset_ref source)
{
    diagnostics::operation_measurement scope{options_.diagnostics,
                                             {"ui.material.resolve", "ui.content"}};
    if (const auto found = instances_.find(source); found != instances_.end())
    {
        return &found->second;
    }

    const auto* authored = load(source);
    const auto* replacement = std::get_if<material_instance>(authored);
    const auto* inherited = replacement ? load(replacement->source) : authored;
    const auto* base = std::get_if<material_template>(inherited);
    if (!base)
    {
        scope.fail();
        return nullptr;
    }

    resolved_material result{base->defaults, base->texture};
    if (base->texture)
    {
        if (!depend_on(*base->texture))
        {
            scope.fail();
            return nullptr;
        }
    }

    if (replacement)
    {
        auto style = ui::try_resolve_material(base->defaults, replacement->parameters);
        if (!style)
        {
            scope.fail();
            return nullptr;
        }

        result.style = *style;
        if (replacement->texture)
        {
            if (base->defaults.kind != ui::material_kind::texture)
            {
                scope.fail();
                return nullptr;
            }

            if (!depend_on(*replacement->texture))
            {
                scope.fail();
                return nullptr;
            }

            result.texture = replacement->texture;
        }
    }

    if (base->shader)
    {
        const auto* binding = shader(*base->shader, base->defaults.kind);
        if (!binding)
        {
            scope.fail();
            return nullptr;
        }

        const auto& [key, text] = *binding;
        result.style.shader = key;
        result.style.shader_source = text;
    }

    return &instances_.emplace(source, result).first->second;
}

/// @brief Missing assets inherit the ordinary field defaults under the same local masks.
std::optional<ui::text_box_options> material_sources::typography(const text_box_definition& box)
{
    if (!box.preset)
    {
        return {};
    }

    const auto ref = box.preset->source;
    auto [entry, added] = typography_.try_emplace(ref);
    if (added)
    {
        std::optional<text_style_preset> parsed;
        const auto info = options_.storage.try_describe(ref);
        if (info.has_value() && depend_on(ref))
        {
            if (auto data = acquire(*info.value_if(), max_text_style_bytes, options_))
            {
                parsed = parse_text_style_xml(*data);
            }
        }

        if (!parsed)
        {
            diagnostics::write(options_.diagnostics, diagnostics::log_level::warning, "ui.text",
                               "Missing or invalid text style " + assets::format_id(ref.id));
        }

        entry->second = parsed.value_or(text_style_preset{"Default", {}});
    }

    return resolve_text_style(box, entry->second);
}

/// @brief Missing or rejected font data falls back to installed families.
std::shared_ptr<const std::string> material_sources::font(const element& node)
{
    if (!node.text_box || !node.text_box->font)
    {
        return {};
    }

    const auto ref = *node.text_box->font;
    auto [entry, added] = fonts_.try_emplace(ref);
    if (added)
    {
        const auto info = options_.storage.try_describe(ref);
        if (info.has_value() && depend_on(ref))
        {
            if (auto data = acquire(*info.value_if(), std::size_t{16} * 1024 * 1024, options_))
            {
                entry->second = std::make_shared<const std::string>(std::move(*data));
            }
        }
    }

    if (added && !entry->second)
    {
        diagnostics::write(options_.diagnostics, diagnostics::log_level::warning, "ui.text",
                           "Missing project font " + assets::format_id(ref.id));
    }

    return entry->second;
}
} // namespace atlas::ui_content::detail
