/** @file @brief Transactional editor commands and bounded history over authored UI values. */
#include "document_session.hpp"
#include <algorithm>
#include <atlas/ui_content/link_validation.hpp>
#include <atomic>
#include <limits>
#include <set>

namespace atlas::editor
{
namespace
{
constexpr std::size_t max_history = 32;   ///< Retained undo or redo revisions.
constexpr std::size_t max_elements = 256; ///< Bootstrap hierarchy capacity.

/// @brief Draft owners distinguish documents even after allocator address reuse.
std::uint64_t session_identity()
{
    static std::atomic<std::uint64_t> next{1};
    auto value = next.load();
    do
    {
        if (value == std::numeric_limits<std::uint64_t>::max())
        {
            return {};
        }
    } while (!next.compare_exchange_weak(value, value + 1));

    return value;
}

/// @brief Compare stable IDs without retaining iterators across vector mutations.
auto find_element(const ui_content::document& source, std::string_view id)
{
    return std::ranges::find(source.elements, id, &ui_content::element::id);
}

/// @brief Retain the newest history without allocating after a candidate is published.
template <class Revision> void retain(std::vector<Revision>& history, Revision previous)
{
    if (history.size() == max_history)
    {
        history.erase(history.begin());
    }

    history.push_back(std::move(previous));
}

/// @brief Remove a complete preorder subtree and retire references to removed siblings.
void remove_subtree(ui_content::document& source, std::string_view id)
{
    std::set<std::string, std::less<>> removed{std::string{id}};
    for (const auto& node : source.elements)
    {
        if (removed.contains(node.parent))
        {
            removed.insert(node.id);
        }
    }

    for (auto& node : source.elements)
    {
        if (node.horizontal && removed.contains(node.horizontal->source))
        {
            node.horizontal.reset();
        }

        if (node.vertical && removed.contains(node.vertical->source))
        {
            node.vertical.reset();
        }
    }

    std::erase_if(source.elements,
                  [&](const auto& node)
                  {
                      return removed.contains(node.id);
                  });
    for (auto& animation : source.animations)
    {
        std::erase_if(animation.clip.tracks,
                      [&](const auto& track)
                      {
                          return removed.contains(track.element);
                      });
    }
}

/// @brief Give a generic leaf visible content and predictable initial geometry.
ui_content::element make_leaf(std::string id, std::string parent)
{
    ui_content::element leaf;
    leaf.id = std::move(id);
    leaf.parent = std::move(parent);
    leaf.panel = ui::leaf_layout{};
    leaf.requested.width = 120;
    leaf.requested.width_fixed = true;
    leaf.requested.height = 42;
    leaf.requested.height_fixed = true;
    leaf.paint.fill = true;
    leaf.paint.color = {0.20f, 0.55f, 0.81f, 1};
    return leaf;
}
} // namespace

/// @brief Create a generic stack that can be edited immediately.
ui_content::document new_document()
{
    ui_content::element root;
    root.id = "root";
    root.panel = ui::vertical_layout{12};
    root.layout.padding = {16, 16, 16, 16};
    root.paint.clip = true;
    return {{}, {root, make_leaf("element_0", root.id)}};
}

/// @brief Construct the initial preview and reserve all history slots.
document_session::document_session(ui_content::document source,
                                   const ui_content::construction& options,
                                   std::shared_ptr<streaming::catalog_streamer> assets)
    : identity_{session_identity()}, options_{options}, asset_mount_{std::move(assets)}
{
    undo_.reserve(max_history);
    redo_.reserve(max_history);
    if (identity_)
    {
        replace(std::move(source), false);
    }
}

/// @brief Borrow immutable authoring values.
const ui_content::document& document_session::document() const noexcept
{
    return current_.source;
}

/// @brief Selection uses authored identity, independent of runtime handles.
std::string_view document_session::selected() const noexcept
{
    return current_.selected;
}

/// @brief Borrow a separate runtime tree to calculate presentation.
ui::element_tree& document_session::preview()
{
    return preview_->tree();
}

/// @brief Resolve an authored selection to its current preview handle.
ui::element_handle document_session::preview_element(std::string_view id) const
{
    return preview_ ? preview_->find(id) : ui::element_handle{};
}

/// @brief Walk from a generated child to the nearest editable placement.
std::string document_session::preview_owner(ui::element_handle target) const
{
    auto& tree = preview_->tree();
    while (target.generation && tree.contains(target))
    {
        if (auto id = preview_->authored_id(target);
            find_element(document(), id) != document().elements.end())
        {
            return id;
        }

        target = tree.parent(target);
    }

    return document().elements.front().id;
}

/// @brief A restored saved revision clears dirty state.
bool document_session::dirty() const noexcept
{
    return current_.id != saved_;
}

/// @brief A local revision counter is scoped to this nonreused document owner.
std::uint64_t document_session::identity() const noexcept
{
    return identity_;
}

/// @brief Repeated checkpoints can recognize the same authoring state without serializing it.
std::uint64_t document_session::revision_id() const noexcept
{
    return current_.id;
}

/// @brief Query whether an earlier revision is retained.
bool document_session::can_undo() const noexcept
{
    return !undo_.empty();
}

/// @brief Query whether a revision can be reapplied.
bool document_session::can_redo() const noexcept
{
    return !redo_.empty();
}

/// @brief Resolve selection by stable ID without rebuilding or creating a history entry.
bool document_session::select(std::string_view id)
{
    if (find_element(document(), id) == document().elements.end())
    {
        return false;
    }

    current_.selected = id;
    return true;
}

/// @brief Give history and save state stable identities without retaining an extra snapshot.
std::uint64_t document_session::allocate_revision()
{
    if (next_revision_ == std::numeric_limits<std::uint64_t>::max())
    {
        return {};
    }

    return next_revision_++;
}

/// @brief Commit one edit and discard redo only after the candidate succeeds.
bool document_session::publish_edit(ui_content::document source, std::string selected,
                                    std::shared_ptr<streaming::catalog_streamer> mount,
                                    const std::function<bool()>& persist)
{
    auto ready = make_preview(source, mount);
    if (!ready)
    {
        return false;
    }

    const auto id = allocate_revision();
    if (!id)
    {
        return false;
    }

    if (persist && !persist())
    {
        return false;
    }

    retain(undo_, std::move(current_));
    current_ = {std::move(source), std::move(selected), id};
    preview_ = std::move(ready);
    if (mount)
    {
        asset_mount_ = std::move(mount);
    }

    redo_.clear();
    return true;
}

/// @brief Allocate a nonconflicting local element identity.
std::string document_session::allocate_element_id(const ui_content::document& source)
{
    std::string id;
    do
    {
        if (next_id_ == std::numeric_limits<std::uint64_t>::max())
        {
            return {};
        }

        id = "element_" + std::to_string(next_id_++);
    } while (find_element(source, id) != source.elements.end());

    return id;
}

/// @brief Apply a command from the authored compatibility shell.
bool document_session::apply(edit_kind command)
{
    auto candidate = document();
    auto selected = current_.selected;
    const auto index =
        static_cast<std::size_t>(find_element(candidate, selected) - candidate.elements.begin());
    if (index == candidate.elements.size())
    {
        return false;
    }

    auto& element = candidate.elements[index];
    switch (command)
    {
        case edit_kind::add_child:
            if (element.generation || std::holds_alternative<ui::leaf_layout>(element.panel) ||
                candidate.elements.size() == max_elements)
            {
                return false;
            }

            selected = allocate_element_id(candidate);
            if (selected.empty())
            {
                return false;
            }
            candidate.elements.push_back(make_leaf(selected, element.id));
            break;
        case edit_kind::remove:
            if (element.parent.empty())
            {
                return false;
            }

            selected = element.parent;
            remove_subtree(candidate, current_.selected);
            break;
        case edit_kind::narrower:
        case edit_kind::wider:
            element.requested.width =
                std::clamp((element.requested.width_fixed ? element.requested.width : 120.f) +
                               (command == edit_kind::wider ? 16.f : -16.f),
                           8.f, 2048.f);
            element.requested.width_fixed = true;
            break;
        case edit_kind::toggle_visible:
            element.requested.visible = !element.requested.visible;
            break;
        default:
            return false;
    }

    return publish_edit(std::move(candidate), std::move(selected));
}

/// @brief Apply one authored property edit using the shared transaction.
bool document_session::edit_element(std::string_view id,
                                    const std::function<void(ui_content::element&)>& edit)
{
    const std::array ids{std::string{id}};
    return edit_elements(ids, edit);
}

/// @brief Apply one property edit to all targets. Stale or invalid candidates return false
/// without publishing or consuming undo history.
bool document_session::edit_elements(std::span<const std::string> ids,
                                     const std::function<void(ui_content::element&)>& edit)
{
    if (ids.empty())
    {
        return false;
    }

    const auto revision = revision_id();
    auto selection = std::string{selected()};
    auto candidate = document();
    for (const auto& id : ids)
    {
        const auto node = std::ranges::find(candidate.elements, id, &ui_content::element::id);
        if (node == candidate.elements.end())
        {
            return false;
        }

        const auto parent = node->parent;
        edit(*node);
        if (revision_id() != revision || selected() != selection || node->id != id ||
            node->parent != parent)
        {
            return false;
        }
    }

    const auto links = ui_content::check_document_links(candidate);
    if (const auto* error = links.error_if())
    {
        diagnostics::write(
            options_.diagnostics, diagnostics::log_level::warning, "editor.inspector",
            error->id + "." + std::string{error->field} + " is not a valid document link");
        return false;
    }

    return publish_hierarchy(std::move(candidate), std::move(selection));
}

/// @brief Validate a retained preview before moving history between stacks.
bool document_session::undo()
{
    if (undo_.empty())
    {
        return false;
    }

    auto ready = make_preview(undo_.back().source);
    if (!ready)
    {
        return false;
    }

    retain(redo_, std::move(current_));
    current_ = std::move(undo_.back());
    undo_.pop_back();
    preview_ = std::move(ready);
    return true;
}

/// @brief Rebuild the exact authored revision using the current composition services.
bool document_session::redo()
{
    if (redo_.empty())
    {
        return false;
    }

    auto ready = make_preview(redo_.back().source);
    if (!ready)
    {
        return false;
    }

    retain(undo_, std::move(current_));
    current_ = std::move(redo_.back());
    redo_.pop_back();
    preview_ = std::move(ready);
    return true;
}

/// @brief Reopening and new-document operations reset history after validated publication.
bool document_session::replace(ui_content::document source, bool saved)
{
    auto ready = make_preview(source);
    if (!ready)
    {
        return false;
    }

    auto root = source.elements.front().id;
    const auto id = allocate_revision();
    if (!id)
    {
        return false;
    }

    current_ = {std::move(source), std::move(root), id};
    preview_ = std::move(ready);
    undo_.clear();
    redo_.clear();
    saved_ = saved ? id : 0;
    return true;
}

/// @brief Restore a valid checkpoint without losing the current edits or saved identity.
bool document_session::restore(ui_content::document source)
{
    auto ready = make_preview(source);
    if (!ready)
    {
        return false;
    }

    auto root = source.elements.front().id;
    const auto id = allocate_revision();
    if (!id)
    {
        return false;
    }

    retain(undo_, std::move(current_));
    current_ = {std::move(source), std::move(root), id};
    preview_ = std::move(ready);
    redo_.clear();
    return true;
}

/// @brief Mark only the last successfully saved revision.
void document_session::mark_saved() noexcept
{
    saved_ = current_.id;
}
} // namespace atlas::editor
