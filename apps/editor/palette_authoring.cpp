/** @file @brief Owner-only project palette drafts preserve accepted state on validation failure. */
#include "palette_authoring.hpp"
#include "editor_theme.hpp"
#include <atlas/diagnostics/services.hpp>

namespace atlas::editor
{
/// @brief Default keys are familiar, but project identity and selection are independent of chrome.
std::shared_ptr<const ui::palette> default_project_palette()
{
    auto definition = editor_preset("dark")->definition();
    definition.contract = "atlas.project.v1";
    return ui::palette::try_compile(std::move(definition));
}

/// @brief Capture no filesystem or mutable application global through this reusable state.
palette_authoring::palette_authoring(palette_authoring_services services,
                                     diagnostics::services sinks)
    : services_{std::move(services)}, sinks_{std::move(sinks)},
      draft_{default_project_palette()->definition()}
{
}

/// @brief Catalog bounds cap browser state; painting will additionally paginate these choices.
std::vector<palette_choice> palette_authoring::choices() const
{
    if (!valid())
    {
        return {};
    }

    auto result = services_.choices();
    if (result.size() > 1024)
    {
        return {};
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
bool palette_authoring::open(assets::asset_ref reference)
{
    diagnostics::operation_measurement scope{sinks_, {"editor.palette.open", "editor.palette"}};
    if (!valid() || reference.type != assets::asset_type::palette)
    {
        scope.fail();
        return false;
    }

    const auto value = services_.read(reference);
    if (!value)
    {
        scope.fail();
        return false;
    }

    auto candidate = value->definition();
    draft_ = std::move(candidate);
    reference_ = reference;
    dirty_ = false;
    return true;
}

/// @brief Compiled sorting, uniqueness and numeric validation are shared with native/prepared UI.
bool palette_authoring::replace(ui::palette_definition candidate)
{
    auto validated = ui::palette::try_compile(std::move(candidate));
    if (!validated)
    {
        return false;
    }

    draft_ = validated->definition();
    dirty_ = true;
    return true;
}

/// @brief Retain draft ownership until source and catalog publication have both succeeded.
bool palette_authoring::save(std::string_view name)
{
    diagnostics::operation_measurement scope{sinks_, {"editor.palette.save", "editor.palette"}};
    const auto candidate = ui::palette::try_compile(draft_);
    if (!valid() || !candidate || !ui::valid_palette_key(name))
    {
        scope.fail();
        return false;
    }

    const auto reference = services_.write(name, *candidate, reference_);
    if (!reference)
    {
        scope.fail();
        return false;
    }

    reference_ = reference;
    dirty_ = false;
    return true;
}

/// @brief Read a fresh catalog generation rather than applying a stale editable buffer.
bool palette_authoring::use()
{
    diagnostics::operation_measurement scope{sinks_, {"editor.palette.select", "editor.palette"}};
    if (!valid() || dirty_ || !reference_)
    {
        scope.fail();
        return false;
    }

    const auto value = services_.read(*reference_);
    if (!value)
    {
        scope.fail();
        return false;
    }

    auto candidate = value->definition();
    if (!services_.activate(*reference_, value))
    {
        scope.fail();
        return false;
    }

    draft_ = std::move(candidate);
    return true;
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
