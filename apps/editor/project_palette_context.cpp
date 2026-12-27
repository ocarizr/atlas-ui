/** @file @brief Failure-safe project palette changes across independent authoring documents. */
#include "document_workspace.hpp"

namespace atlas::editor
{
/// @brief Share the host selection without exposing editor theme preferences to content.
const std::shared_ptr<ui::palette_context>& document_session::palette_context() const noexcept
{
    return options_.palette;
}

/// @brief A new contract reconstructs privately; ordinary theme colors only repaint bindings.
bool document_session::select_palette(std::shared_ptr<const ui::palette> candidate,
                                      const std::function<bool()>& persist)
{
    if (!candidate)
    {
        return false;
    }

    if (options_.palette && !options_.palette->snapshot())
    {
        return false;
    }

    if (options_.palette && options_.palette->snapshot()->compatible(*candidate))
    {
        if (persist && !persist())
        {
            return false;
        }

        if (!options_.palette->select(std::move(candidate)))
        {
            return false;
        }

        preview_->refresh_palette();
        return true;
    }

    auto context =
        std::make_shared<ui::palette_context>(std::move(candidate), options_.diagnostics);
    auto ready = make_preview(document(), {}, context);
    if (!ready)
    {
        return false;
    }

    if (persist && !persist())
    {
        return false;
    }

    options_.palette = std::move(context);
    preview_ = std::move(ready);
    return true;
}

/// @brief Build every replacement before any persistent or visible state is changed.
bool document_workspace::select_palette(std::shared_ptr<const ui::palette> candidate,
                                        const std::function<bool()>& persist)
{
    if (!candidate)
    {
        return false;
    }

    if (options_.palette && !options_.palette->snapshot())
    {
        return false;
    }

    if (options_.palette && options_.palette->snapshot()->compatible(*candidate))
    {
        if (persist && !persist())
        {
            return false;
        }

        if (!options_.palette->select(std::move(candidate)))
        {
            return false;
        }

        for (auto& entry : entries_)
        {
            entry.view->preview_->refresh_palette();
        }

        return true;
    }

    auto context =
        std::make_shared<ui::palette_context>(std::move(candidate), options_.diagnostics);
    std::vector<std::unique_ptr<ui_content::instance>> previews;
    previews.reserve(entries_.size());
    for (auto& entry : entries_)
    {
        previews.push_back(entry.view->make_preview(entry.view->document(), {}, context));
        if (!previews.back())
        {
            return false;
        }
    }

    if (persist && !persist())
    {
        return false;
    }

    for (std::size_t i = 0; i < entries_.size(); ++i)
    {
        entries_[i].view->options_.palette = context;
        entries_[i].view->preview_ = std::move(previews[i]);
    }

    options_.palette = std::move(context);
    return true;
}
} // namespace atlas::editor
