/** @file @brief Document references and previews retain immutable catalog service lifetimes. */
#include "asset_analysis.hpp"
#include "document_workspace.hpp"
#include "widget_preview.hpp"
#include <algorithm>
#include <atlas/diagnostics/instrumentation.hpp>

namespace atlas::editor
{
/// @brief Read the active instance's inherited texture if the authored element is realized.
std::optional<assets::asset_ref> document_session::preview_texture(std::string_view element) const
{
    return preview_element(element).generation ? preview_->texture(element) : std::nullopt;
}

namespace
{
/// @brief Reuse assigned references and allocate one bounded collision-free local alias.
template <class Entries>
bool register_reference(Entries& entries, assets::asset_ref reference, std::string_view prefix)
{
    if (std::ranges::any_of(entries,
                            [&](const auto& value)
                            {
                                return value.source == reference;
                            }))
    {
        return false;
    }

    if (entries.size() >= 64)
    {
        throw std::length_error("Document reference limit exceeded");
    }

    for (std::size_t i = 0; i < 65; ++i)
    {
        auto name = std::string{prefix} + std::to_string(i);
        if (std::ranges::none_of(entries,
                                 [&](const auto& value)
                                 {
                                     return value.name == name;
                                 }))
        {
            entries.push_back({std::move(name), reference});
            return true;
        }
    }

    throw std::length_error("Document reference aliases exhausted");
}
} // namespace

/// @brief A retained catalog snapshot provides source bytes throughout preview and history edits.
std::unique_ptr<ui_content::instance>
document_session::make_preview(const ui_content::document& source,
                               const std::shared_ptr<streaming::catalog_streamer>& mount,
                               std::shared_ptr<ui::palette_context> palette,
                               std::span<const preview_override> overrides, bool inspection)
{
    const diagnostics::operation_scope scope{options_.diagnostics,
                                             {"editor.preview.build", "editor"}};
    if (source.elements.empty() || source.elements.size() > 256)
    {
        throw std::invalid_argument("Editor document must contain 1 to 256 elements");
    }

    const auto& selected = mount ? mount : asset_mount_;
    ui_content::construction effective{selected ? *selected : options_.storage,
                                       options_.factories,
                                       options_.memory,
                                       options_.diagnostics,
                                       options_.reads,
                                       options_.script_diagnostics,
                                       options_.services,
                                       options_.materials,
                                       options_.model_schemas,
                                       options_.staged,
                                       options_.navigation,
                                       options_.navigate,
                                       options_.dispatch_event,
                                       palette ? std::move(palette) : options_.palette,
                                       options_.widgets,
                                       options_.generation,
                                       options_.dispatch_entry_event,
                                       options_.immutable_collections,
                                       false};
    if (inspection)
    {
        effective.navigate = {};
        effective.dispatch_event = {};
        effective.dispatch_entry_event = {};
        effective.services = {};
    }

    try
    {
        auto preview = ui_content::instance::build(widget_preview(source), effective);
        if (!overrides.empty() || std::ranges::any_of(source.elements,
                                                      [](const auto& node)
                                                      {
                                                          return !node.properties.empty();
                                                      }))
        {
            preview->begin_models(2);
            auto& tree = preview->tree();
            tree.commands().begin_frame(2);
            for (const auto& override : overrides)
            {
                auto& model = preview->model(override.context);
                model.set(model.description().field(override.field), override.value);
            }

            preview->synchronize();
            tree.apply(tree.commands().seal());
        }

        return preview;
    }
    catch (const std::out_of_range&)
    {
        bool missing = false;
        for (const auto ref : asset_references(source))
        {
            try
            {
                (void)effective.storage.describe(ref);
            }
            catch (const std::out_of_range&)
            {
                missing = true;
            }
        }

        if (!missing)
        {
            throw;
        }

        diagnostics::write(options_.diagnostics, diagnostics::log_level::warning, "editor.preview",
                           "Preview placeholder: referenced assets are unavailable");
        auto placeholder = new_document();
        placeholder.elements.back().paint.color = {0.7F, 0.15F, 0.2F, 1};
        return ui_content::instance::build(placeholder, effective);
    }
}

/// @brief Selection-based reference editing is transactional and participates in document history.
void document_session::assign_asset(assets::asset_ref reference,
                                    std::shared_ptr<streaming::catalog_streamer> mount,
                                    std::string_view element)
{
    if (!mount)
    {
        throw std::invalid_argument("Asset assignment requires a preview mount");
    }

    (void)mount->describe(reference);
    auto candidate = document();
    auto selected_id = current_.selected;
    const auto found =
        std::ranges::find(candidate.elements, element.empty() ? current_.selected : element,
                          &ui_content::element::id);
    if (found == candidate.elements.end())
    {
        throw std::invalid_argument("Unknown asset drop destination");
    }

    auto& node = *found;
    if (reference.type == assets::asset_type::texture)
    {
        node.texture = reference;
        node.material.reset();
        node.paint.material.reset();
        node.paint.fill = true;
    }
    else if (reference.type == assets::asset_type::material)
    {
        node.material = reference;
        node.texture.reset();
        node.paint.material.reset();
        node.paint.fill = true;
    }
    else if (reference.type == assets::asset_type::widget)
    {
        if (!register_reference(candidate.entry_templates, reference, "entry_"))
        {
            return;
        }
    }
    else if (reference.type == assets::asset_type::view_model)
    {
        if (!register_reference(candidate.models, reference, "model_"))
        {
            return;
        }
    }
    else
    {
        throw std::invalid_argument("Assignment requires a texture, material, widget or ViewModel");
    }

    auto ready = make_preview(candidate, mount);
    const auto revision = allocate_revision();
    auto old_mount = std::move(asset_mount_);
    auto old_preview = std::move(preview_);
    if (undo_.size() == 32)
    {
        undo_.erase(undo_.begin());
    }

    undo_.push_back(std::move(current_));
    current_ = {std::move(candidate), std::move(selected_id), revision};
    asset_mount_ = std::move(mount);
    preview_ = std::move(ready);
    redo_.clear();
}

/// @brief Build privately before releasing the previous preview and its retained mount.
void document_session::refresh_assets(std::shared_ptr<streaming::catalog_streamer> mount)
{
    if (!mount)
    {
        throw std::invalid_argument("Preview refresh requires a catalog mount");
    }

    auto ready = make_preview(document(), mount);
    auto old_mount = std::move(asset_mount_);
    auto old_preview = std::move(preview_);
    asset_mount_ = std::move(mount);
    preview_ = std::move(ready);
}

/// @brief Derived previews change without adding document history or clearing recovery state.
void document_workspace::refresh_assets(const std::shared_ptr<streaming::catalog_streamer>& mount,
                                        const std::function<void()>& persist)
{
    if (!mount)
    {
        throw std::invalid_argument("Preview refresh requires a catalog mount");
    }

    std::vector<std::unique_ptr<ui_content::instance>> previews;
    previews.reserve(entries_.size());
    for (auto& entry : entries_)
    {
        previews.push_back(entry.view->make_preview(entry.view->document(), mount));
    }

    if (persist)
    {
        persist();
    }

    for (std::size_t index = 0; index < entries_.size(); ++index)
    {
        auto& view = *entries_.at(index).view;
        auto previous = std::move(view.asset_mount_);
        view.preview_ = std::move(previews.at(index));
        view.asset_mount_ = mount;
    }
}

/// @brief History is a live consumer because undo can restore a reference.
bool document_session::references_asset(assets::asset_ref reference) const
{
    const auto uses = [&](const ui_content::document& source)
    {
        const auto refs = asset_references(source);
        return std::ranges::find(refs, reference) != refs.end();
    };
    return uses(document()) ||
           std::ranges::any_of(undo_,
                               [&](const auto& item)
                               {
                                   return uses(item.source);
                               }) ||
           std::ranges::any_of(redo_,
                               [&](const auto& item)
                               {
                                   return uses(item.source);
                               });
}

/// @brief Removing catalog assets must respect active and retained document state.
bool document_workspace::references_asset(assets::asset_ref reference) const
{
    return std::ranges::any_of(entries_,
                               [&](const auto& entry)
                               {
                                   return entry.view->references_asset(reference);
                               });
}
} // namespace atlas::editor
