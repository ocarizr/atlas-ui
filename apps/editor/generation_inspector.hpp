/** @file @brief Staged generator controls for the selected authored stack or grid. */
#pragma once
#include "panels.hpp"

namespace atlas::editor
{
/// @brief Keep generator drafts separate from the source and running preview.
class generation_inspector
{
  public:
    bool visible = false; ///< Dedicated inspector mode.
    /// @brief Present settings using ordinary accessible Atlas controls.
    void append(panel_plan& plan, const document_session& session);
    /// @brief Apply one deferred owner command.
    bool execute(std::string_view command, document_session& session);

  private:
    bool execute_virtual(std::string_view command,
                         const document_session& session); ///< Stage extents.
    /// @brief Reset stale drafts before reading or changing settings.
    void synchronize(const document_session& session);
    ui_content::generation_definition draft_; ///< Unpublished generator settings.
    bool enabled_ = false;                    ///< Authored/generated mode draft.
    std::string element_;                     ///< Selection identity used to retire stale drafts.
    std::uint64_t owner_ = 0;    ///< Draft owner; revision numbers are local to a document.
    std::uint64_t revision_ = 0; ///< Authored revision associated with the draft.
    std::size_t page_ = 0;       ///< Bounded settings page.
    std::string status_;         ///< Last successful application status.
};
} // namespace atlas::editor
