/** @file @brief Owner-only project palette drafts preserve accepted state on validation failure. */
#include "palette_authoring.hpp"
#include "editor_theme.hpp"
#include <atlas/diagnostics/instrumentation.hpp>

namespace atlas::editor
{
/// @brief Default keys are familiar, but project identity and selection are independent of chrome.
std::shared_ptr<const ui::palette> default_project_palette()
{
    auto definition = editor_preset("dark")->definition();
    definition.contract = "atlas.project.v1";
    return ui::palette::compile(std::move(definition));
}

/// @brief Capture no filesystem or mutable application global through this reusable state.
palette_authoring::palette_authoring(palette_authoring_services services,
                                     diagnostics::services sinks)
    : services_{std::move(services)}, sinks_{std::move(sinks)},
      draft_{default_project_palette()->definition()}
{
    if (!services_.choices || !services_.read || !services_.write || !services_.activate)
    {
        throw std::invalid_argument("Palette authoring requires complete project services");
    }
}

/// @brief Catalog bounds cap browser state; painting will additionally paginate these choices.
std::vector<palette_choice> palette_authoring::choices() const
{
    auto result = services_.choices();
    if (result.size() > 1024)
    {
        throw std::length_error("Too many project palettes");
    }

    return result;
}

/// @brief No implicit overwriting or activation occurs when creating another variant.
void palette_authoring::create()
{
    auto candidate = default_project_palette()->definition();
    draft_ = std::move(candidate);
    reference_.reset();
    dirty_ = true;
}

/// @brief A failed or wrongly typed read leaves the current draft available to the author.
void palette_authoring::open(assets::asset_ref reference)
{
    const diagnostics::operation_scope scope{sinks_, {"editor.palette.open", "editor.palette"}};
    if (reference.type != assets::asset_type::palette)
    {
        throw std::invalid_argument("Expected palette asset");
    }

    const auto value = services_.read(reference);
    if (!value)
    {
        throw std::runtime_error("Palette service returned no value");
    }

    auto candidate = value->definition();
    draft_ = std::move(candidate);
    reference_ = reference;
    dirty_ = false;
}

/// @brief Compiled sorting, uniqueness and numeric validation are shared with native/prepared UI.
void palette_authoring::replace(ui::palette_definition candidate)
{
    auto validated = ui::palette::compile(std::move(candidate))->definition();
    draft_ = std::move(validated);
    dirty_ = true;
}

/// @brief Retain draft ownership until source and catalog publication have both succeeded.
void palette_authoring::save(std::string_view name)
{
    const diagnostics::operation_scope scope{sinks_, {"editor.palette.save", "editor.palette"}};
    const auto candidate = ui::palette::compile(draft_);
    if (!ui::valid_palette_key(name))
    {
        throw std::invalid_argument("Palette name must be a bounded identifier");
    }

    const auto reference = services_.write(name, *candidate, reference_);
    reference_ = reference;
    dirty_ = false;
}

/// @brief Read a fresh catalog generation rather than applying a stale editable buffer.
void palette_authoring::use()
{
    const diagnostics::operation_scope scope{sinks_, {"editor.palette.select", "editor.palette"}};
    if (dirty_ || !reference_)
    {
        throw std::logic_error("Save the palette before using it in previews");
    }

    const auto value = services_.read(*reference_);
    if (!value)
    {
        throw std::runtime_error("Palette service returned no value");
    }

    auto candidate = value->definition();
    services_.activate(*reference_, value);
    draft_ = std::move(candidate);
}

/// @brief Borrow staged values until the next owner edit.
const ui::palette_definition& palette_authoring::definition() const noexcept
{
    return draft_;
}

/// @brief Source identity is independent of catalog row order and revision locators.
std::optional<assets::asset_ref> palette_authoring::reference() const noexcept
{
    return reference_;
}

/// @brief Report unsaved changes independently of the current preview selection.
bool palette_authoring::dirty() const noexcept
{
    return dirty_;
} ///< Unsaved state.
} // namespace atlas::editor
