/** @file @brief Bounded editor snapshots under a fixed sequence of accepted edits. */
#include "../data_behavior/sample.hpp"
#include <atlas/editor_flow/session.hpp>

namespace atlas::editor_flow
{
/// @brief A single persistent screen makes the history limit the independent variable.
document initial()
{
    document source;
    source.id = "settings_flow";
    const assets::asset_ref menu{{assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23"), 1},
                                 assets::asset_type::menu};
    source.graph.regions = {{"viewport", "home", ""}};
    source.graph.screens = {{"home", "viewport", menu}};
    source.layout = {{{item_kind::screen, "home"}, "Settings screen title", 10, 20}};
    source.selection = {item_kind::screen, "home"};
    return source;
}

/// @brief Exhaust both directions without cloning document data.
bool navigate(session& editor, std::size_t limit)
{
    const auto last = editor.revision();
    for (std::size_t i = 0; i < limit; ++i)
    {
        if (!editor.undo())
        {
            return false;
        }
    }

    if (editor.undo() || editor.revision() == last)
    {
        return false;
    }

    for (std::size_t i = 0; i < limit; ++i)
    {
        if (!editor.redo())
        {
            return false;
        }
    }

    return !editor.redo() && editor.revision() == last;
}

/// @brief Keep the last valid publication while editing and compiling a broken reference.
bool history_case(std::size_t limit)
{
    behavior::sample open, publish, edits, travel, failed;
    {
        auto source = initial();
        open.start();
        session editor{std::move(source), true, limit};
        if (!open.finish("open", limit, {500 + 60 * limit}) || !editor.valid())
        {
            return false;
        }

        publish.start();
        const auto candidate = editor.compile();
        if (!candidate || !editor.publish(*candidate) || !publish.finish("publish", limit, {768}))
        {
            return false;
        }

        const auto previous = editor.published();
        // The first accessor also initializes the process-lifetime empty fallback.
        if (editor.current().layout.size() != 1)
        {
            return false;
        }

        edits.start();
        for (int i = 0; i < 64; ++i)
        {
            auto next = editor.current();
            next.layout.front().x = i;
            if (!editor.apply(std::move(next)))
            {
                return false;
            }
        }

        if (!edits.finish("edits", limit, {2048 + 768 * limit}) || editor.publish(*candidate))
        {
            return false;
        }

        travel.start();
        if (!navigate(editor, limit) || !travel.finish("undo_redo", limit, {0}))
        {
            return false;
        }

        auto invalid = editor.current();
        invalid.graph.regions.front().initial = "missing";
        if (!editor.apply(std::move(invalid)))
        {
            return false;
        }

        failed.start();
        const auto rejected = editor.compile();
        if (!failed.finish("invalid", limit, {512}) || rejected || editor.published() != previous)
        {
            return false;
        }
    }
    return open.balanced() && publish.balanced() && edits.balanced() && travel.balanced() &&
           failed.balanced();
}
} // namespace atlas::editor_flow

/// @brief Use identical edits with two independent retention limits.
int main()
{
    return atlas::editor_flow::history_case(2) && atlas::editor_flow::history_case(32) ? 0 : 1;
}
