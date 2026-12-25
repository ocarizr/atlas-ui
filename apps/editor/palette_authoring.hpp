/** @file @brief Project-owned palette drafts and explicit source/preview publication. */
#pragma once
#include <atlas/ui_content/palette.hpp>

namespace atlas::editor
{
/// @brief Bounded browser choice uses a stable asset reference, never a native path.
struct palette_choice
{
    assets::asset_ref reference; ///< Exact typed catalog identity.
    std::string name;            ///< Project-relative source label.
};

/// @brief The application owns storage and preview integration; authoring performs no file I/O.
struct palette_authoring_services
{
    std::function<std::vector<palette_choice>()>
        choices; ///< Current project palette registrations.
    std::function<std::shared_ptr<const ui::palette>(assets::asset_ref)> read; ///< Streamer-backed.
    std::function<std::optional<assets::asset_ref>(std::string_view, const ui::palette&,
                                                   std::optional<assets::asset_ref>)>
        write; ///< Copy-on-write save.
    /// @brief Validate previews and persist selection before changing any live context.
    std::function<bool(assets::asset_ref, std::shared_ptr<const ui::palette>)> activate;
};

[[nodiscard]] std::shared_ptr<const ui::palette>
default_project_palette(); ///< Independent contract.

/// @brief One owner draft; Save updates source, Use explicitly selects a saved revision.
class palette_authoring
{
  public:
    explicit palette_authoring(palette_authoring_services services,
                               diagnostics::services sinks = {}); ///< Require complete callbacks.
    [[nodiscard]] std::vector<palette_choice> choices() const;    ///< At most 1024 catalog choices.

    [[nodiscard]] bool valid() const noexcept
    {
        return services_.choices && services_.read && services_.write && services_.activate;
    } ///< Complete project adapters.

    void create(); ///< Start an independent default contract without touching disk or preview.
    bool open(assets::asset_ref reference); ///< Read completely before replacing a draft.
    [[nodiscard]] bool
    replace(ui::palette_definition candidate); ///< Validate every name and color before edit.
    bool save(std::string_view name);          ///< Canonical XML source is persisted by the host.
    bool use(); ///< Reject unsaved edits; reload and activate the current saved asset generation.
    [[nodiscard]] const ui::palette_definition& definition() const noexcept;   ///< Staged values.
    [[nodiscard]] std::optional<assets::asset_ref> reference() const noexcept; ///< Draft source.
    [[nodiscard]] bool dirty() const noexcept; ///< Draft needs Save before Use.
  private:
    palette_authoring_services services_;        ///< Outlived by the composition-root services.
    diagnostics::services sinks_;                ///< Optional owner logging and profiling.
    ui::palette_definition draft_;               ///< Bounded complete staged contract.
    std::optional<assets::asset_ref> reference_; ///< Empty until a new asset is saved.
    bool dirty_ = true;                          ///< New drafts have no durable source.
};
} // namespace atlas::editor
