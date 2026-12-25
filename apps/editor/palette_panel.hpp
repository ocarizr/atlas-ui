/** @file @brief Paginated project palette browser and staged semantic color authoring controls. */
#pragma once
#include "palette_authoring.hpp"
#include "panels.hpp"
#include <atlas/input/text_entry.hpp>

namespace atlas::editor
{
/// @brief Inspector-only state, isolated from editor theme preferences and UI document history.
class palette_panel
{
  public:
    /// @brief Retain callbacks until the editor view releases the panel.
    explicit palette_panel(palette_authoring_services services, diagnostics::services sinks = {});
    void append(panel_plan& plan); ///< Materialize only one bounded page of actionable controls.
    void execute(std::string_view action); ///< Validate each explicit edit/save/selection action.
    bool input(std::span<const input::event> events); ///< Bounded UTF-8 drafts, Enter/Escape/blur.
    bool visible = false; ///< Dedicated inspector mode; other inspectors are covered.
  private:
    void commit_field(); ///< Rejected values keep the previous model and editable text.
    void action(std::string_view command); ///< Owner command implementation with visible failures.
    void edit(std::string_view command);   ///< Swatch navigation and validated draft-only edits.
    palette_authoring model_;              ///< Complete bounded palette authoring state.
    diagnostics::services sinks_; ///< Optional owner diagnostics for rejected editor operations.
    input::text_entry text_ = input::text_entry::bounded<1024>(); ///< Same committed-Unicode entry
                                                                  ///< contract as other inspectors.
    std::string editing_;          ///< Active field name, empty outside text entry.
    std::string name_ = "palette"; ///< New source filename identifier, not an absolute path.
    std::string status_;           ///< Readable validation or storage result.
    std::size_t key_ = 0;          ///< Selected key in sorted staged values.
    std::size_t page_ = 0;         ///< One page shared by browser or field rows.
    bool browser_ = true;          ///< Browser versus draft fields.
};
} // namespace atlas::editor
