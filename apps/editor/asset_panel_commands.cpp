/** @file @brief Owner-only file selection, catalog edits and typed document assignment. */
#include "asset_panel.hpp"
#include <algorithm>
#include <atlas/ui_renderer/paint_renderer.hpp>
#include <utility>

namespace atlas::editor
{
namespace
{
/// @brief Both fixed material families share a pixel entry but require different bindings.
bool validate_shader(std::span<const std::uint8_t> bytes)
{
    const std::string_view source{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    return ui_renderer::reflect_material_parameters({1, ui::material_kind::shape, source})
               .has_value() ||
           ui_renderer::reflect_material_parameters({1, ui::material_kind::texture, source})
               .has_value();
}
} // namespace

/// @brief Propose an unused name in the authorized widget script folder.
std::string asset_panel::widget_script_destination(std::string_view stem) const
{
    constexpr std::string_view allowed =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-";
    auto name = std::string{stem.substr(0, 125)};
    std::ranges::replace_if(
        name,
        [&](char letter)
        {
            return allowed.find(letter) == allowed.npos;
        },
        '_');
    const auto base = "widgets/" + (name.empty() ? "widget" : name);
    const auto records = catalog_records();
    for (unsigned index = 0; index < 128; ++index)
    {
        auto path = base + (index ? "_" + std::to_string(index) : std::string{}) + ".lua";
        std::error_code ec;
        const auto location = repository_.locate({"script", path});
        if (location.empty())
        {
            return {};
        }

        if (!std::filesystem::exists(location, ec) && !ec &&
            std::ranges::none_of(records,
                                 [&](const auto& entry)
                                 {
                                     return entry.source.root == "script" &&
                                            fold_content_name(entry.source.path) ==
                                                fold_content_name(path);
                                 }))
        {
            return path;
        }
    }

    return {};
}

/// @brief Validate the widget and persist source and catalog before publishing its edit.
bool asset_panel::create_widget_script(document_session& widget, std::string destination,
                                       std::string context, jobs::job_system& jobs,
                                       const diagnostics::services& sinks)
{
    if (widget.document().script ||
        std::ranges::find(widget.document().models, context, &ui_content::model_context::name) ==
            widget.document().models.end())
    {
        return false;
    }

    const auto attach = [&](assets::asset_ref ref, const assets::catalog& candidate,
                            const std::function<bool()>& persist)
    {
        auto mount = mount_editor_assets(repository_, root_, jobs, sinks, &candidate);
        return mount &&
               widget.set_widget_behavior(ui_content::widget_behavior{{ref, std::move(context)}},
                                          std::move(mount), persist);
    };
    if (destination.empty() ||
        !save_widget_script(repository_, {"script", std::move(destination)}, attach))
    {
        return false;
    }

    files_.reset();
    return true;
}

/// @brief Resolve the workspace and registered locator at invocation time.
bool asset_panel::open_code(std::optional<assets::asset_ref> source) const
{
    const auto* project = repository_.project_layout();
    if (!project)
    {
        return false;
    }

    const auto workspace = application::authorize_project_path(
        project->root(), project->root() / "project.code-workspace");
    std::error_code ec;
    if (!workspace)
    {
        return false;
    }

    std::vector paths{*workspace};
    if (!std::filesystem::is_regular_file(paths.front(), ec))
    {
        return false;
    }

    if (source)
    {
        if (source->type != assets::asset_type::shader &&
            source->type != assets::asset_type::script)
        {
            return false;
        }

        const auto records = catalog_records();
        const auto record = std::ranges::find(records, *source, &assets::asset_record::reference);
        if (record == records.end())
        {
            return false;
        }

        const auto path = repository_.locate(record->source);
        const auto status = std::filesystem::status(path, ec);
        constexpr auto write = std::filesystem::perms::owner_write |
                               std::filesystem::perms::group_write |
                               std::filesystem::perms::others_write;
        if (!std::filesystem::is_regular_file(status) ||
            (status.permissions() & write) == std::filesystem::perms::none)
        {
            return false;
        }

        paths.push_back(path);
    }

    return launch_code_ && launch_code_(paths);
}

/// @brief Look up the stable ID in the current catalog, never a dragged path or selected row.
bool asset_panel::drop(assets::asset_id identity, std::string_view target,
                       document_session& document, jobs::job_system& jobs,
                       const diagnostics::services& sinks)
{
    const auto catalog = repository_.snapshot();
    const auto& records = catalog.document().records;
    const auto found = std::ranges::find_if(records,
                                            [&](const auto& row)
                                            {
                                                return row.reference.id == identity;
                                            });
    if (found == records.end())
    {
        return false;
    }

    return document.assign_asset(found->reference,
                                 mount_editor_assets(repository_, root_, jobs, sinks), target);
}

/// @brief The repository validates the destination before accepting the selected source.
bool asset_panel::transfer(control_kind kind)
{
    std::optional<assets::asset_ref> ref;
    if (kind != control_kind::assets_import)
    {
        ref = selected();
        if (!ref)
        {
            return false;
        }
    }

    if (kind == control_kind::assets_refresh && ref)
    {
        const auto& records = repository_.snapshot().document().records;
        const auto found = std::ranges::find(records, *ref, &assets::asset_record::reference);
        asset_transfer request{{}, found->source, ref->type, ref, false};
        const bool shader = ref->type == assets::asset_type::shader;
        if (shader)
        {
            request.validate_candidate = validate_shader;
        }

        if (!repository_.begin(std::move(request)))
        {
            return false;
        }

        refreshing_shader_ = shader ? ref : std::nullopt;
        return true;
    }

    const auto type = ref ? ref->type : type_;
    const auto records = catalog_records();
    const auto existing =
        ref ? std::ranges::find(records, *ref, &assets::asset_record::reference) : records.end();
    auto key =
        existing == records.end() ? std::string{assets::format_type(type)} : existing->source.root;
    const auto* project = repository_.project_layout();
    const auto* base = project ? project->source_root(key) : nullptr;
    if (project && !base)
    {
        return false;
    }

    auto directory = base ? *base : root_ / key;
    const auto source = choose_asset_file(directory, kind == control_kind::assets_move);
    if (!source)
    {
        return true;
    }

    if (source->empty())
    {
        return false;
    }

    if (project && type == assets::asset_type::script && !ref)
    {
        const auto* app = project->source_root("application_script");
        if (!app)
        {
            return false;
        }

        const auto& application_root = *app;
        const auto relative = source->lexically_relative(application_root);
        if (!relative.empty() && !relative.has_root_path() && *relative.begin() != "..")
        {
            key = "application_script";
            directory = application_root;
        }
    }

    const auto relative = source->lexically_relative(directory);
    const bool inside = !relative.empty() && !relative.is_absolute() && *relative.begin() != "..";
    const auto name = inside ? relative.generic_string() : source->filename().generic_string();
    asset_transfer request{*source, {std::move(key), name}, type, ref, !inside};
    if (kind == control_kind::assets_move && ref)
    {
        if (!inside)
        {
            return false;
        }

        const auto& current_records = repository_.snapshot().document().records;
        const auto found =
            std::ranges::find(current_records, *ref, &assets::asset_record::reference);
        request.source = repository_.locate(found->source);
        request.copy = true;
    }

    return repository_.begin(std::move(request));
}

/// @brief Return whether metadata changed, keeping document histories as deletion roots.
bool asset_panel::mutate(control_kind kind, document_workspace* documents)
{
    const auto ref = selected();
    if ((kind == control_kind::assets_settings || kind == control_kind::assets_remove) && !ref)
    {
        return false;
    }

    const auto referenced = [documents](assets::asset_ref ref)
    {
        return documents && documents->references_asset(ref);
    };
    switch (kind)
    {
        case control_kind::assets_undo:
            return repository_.undo(referenced);
        case control_kind::assets_redo:
            return repository_.redo(referenced);
        case control_kind::assets_settings:
        {
            const auto& records = repository_.snapshot().document().records;
            const auto found = std::ranges::find(records, *ref, &assets::asset_record::reference);
            return repository_.configure(*ref, found->settings_version + 1);
        }
        case control_kind::assets_remove:
            if (documents && documents->references_asset(*ref))
            {
                return false;
            }
            if (!repository_.remove(*ref))
            {
                return false;
            }
            selected_.reset();
            break;
        default:
            return false;
    }

    return true;
}

/// @brief Resolve selection by persistent ID across all visible asset types.
bool asset_panel::select_asset(std::string_view identity)
{
    const auto parsed = assets::try_parse_id(identity);
    if (!parsed.has_value())
    {
        return false;
    }

    const auto id = *parsed.value_if();
    const auto records = catalog_records();
    const auto found = std::ranges::find(records, id,
                                         [](const auto& row)
                                         {
                                             return row.reference.id;
                                         });
    if (found == records.end())
    {
        return false;
    }

    selected_ = found->reference;
    return true;
}

/// @brief Route browser commands and stage dependent document updates on material save.
void asset_panel::execute_content(std::string_view target, document_workspace* documents,
                                  jobs::job_system& jobs, const diagnostics::services& sinks)
{
    if (target == "material/open-source")
    {
        if (const auto shader = materials_.active_shader())
        {
            if (!open_code(shader))
            {
                status_ = "Cannot open shader source";
            }
        }

        return;
    }

    if (target.starts_with("material/"))
    {
        const auto publish = [&](assets::asset_ref, const assets::catalog& candidate,
                                 const std::function<bool()>& persist)
        {
            if (documents)
            {
                return documents->refresh_assets(
                    mount_editor_assets(repository_, root_, jobs, sinks, &candidate), persist);
            }
            else
            {
                return persist();
            }
        };
        if (const auto ref = materials_.execute(target.substr(9), jobs, sinks, publish))
        {
            selected_ = ref;
            files_.reset();
        }

        return;
    }

    content_command(target);
}

/// @brief Open a document or registered shader through the appropriate owner.
bool asset_panel::open_selected(std::string_view target, document_workspace* documents,
                                jobs::job_system& jobs, const diagnostics::services& sinks)
{
    if (!target.empty())
    {
        if (!select_asset(target))
        {
            return false;
        }
    }

    const auto chosen = selected();
    if (!chosen)
    {
        return false;
    }

    const auto ref = *chosen;
    if (ref.type == assets::asset_type::shader)
    {
        return open_code(ref);
    }

    if (!documents || !assets::is_ui(ref.type))
    {
        return false;
    }

    const auto& records = repository_.snapshot().document().records;
    const auto found = std::ranges::find(records, ref, &assets::asset_record::reference);
    auto mount = mount_editor_assets(repository_, root_, jobs, sinks);
    return mount && documents->open(repository_.locate(found->source), std::move(mount));
}

/// @brief Commands are evaluated after event dispatch, using the currently selected stable ID.
bool asset_panel::execute(const control_action& action, document_workspace* documents,
                          jobs::job_system& jobs, const diagnostics::services& sinks)
{
    if (action.kind != control_kind::assets_shader_select)
    {
        shader_click_ = {};
    }

    switch (action.kind)
    {
        case control_kind::assets_toggle:
            visible = !visible;
            return true;
        case control_kind::assets_type:
            type_ = static_cast<assets::asset_type>(
                (static_cast<unsigned>(type_) + 1) %
                (static_cast<unsigned>(assets::asset_type::palette) + 1));
            selected_.reset();
            page_ = 0;
            break;
        case control_kind::assets_content:
            execute_content(action.target, documents, jobs, sinks);
            return true;
        case control_kind::assets_select:
            if (!select_asset(action.target))
            {
                status_ = "Selected asset is unavailable";
                return false;
            }
            materials_.select(*selected_, jobs, sinks);
            break;
        case control_kind::assets_shader_select:
            if (!select_shader(action.target))
            {
                return false;
            }
            break;
        case control_kind::assets_import:
        case control_kind::assets_move:
        case control_kind::assets_relink:
        case control_kind::assets_refresh:
            if (!transfer(action.kind))
            {
                status_ = "Asset transfer rejected";
                return false;
            }
            break;
        case control_kind::assets_cancel:
            repository_.cancel();
            refreshing_shader_.reset();
            break;
        case control_kind::assets_undo:
        case control_kind::assets_redo:
        case control_kind::assets_settings:
        case control_kind::assets_remove:
            if (!mutate(action.kind, documents))
            {
                status_ = "Asset update rejected";
                return false;
            }
            if (documents &&
                !documents->refresh_assets(mount_editor_assets(repository_, root_, jobs, sinks)))
            {
                status_ = "Preview refresh failed";
                return false;
            }
            break;
        case control_kind::assets_next:
            ++page_;
            break;
        case control_kind::assets_assign:
            if (!documents || !documents->try_active() || !selected())
            {
                return false;
            }
            if (!documents->active().assign_asset(
                    *selected_, mount_editor_assets(repository_, root_, jobs, sinks)))
            {
                status_ = "Asset assignment rejected";
                return false;
            }
            break;
        case control_kind::assets_open:
            if (!open_selected(action.target, documents, jobs, sinks))
            {
                status_ = "Cannot open source";
                return false;
            }
            break;
        default:
            return false;
    }

    status_ = refreshing_shader_ ? "Validating shader source..." : "Ready";
    if (action.kind == control_kind::assets_undo || action.kind == control_kind::assets_redo ||
        action.kind == control_kind::assets_remove)
    {
        files_.reset();
    }

    return true;
}

/// @brief Detect a second shader click without launching a stale source.
bool asset_panel::select_shader(std::string_view identity)
{
    const auto previous = selected_;
    const auto now = std::chrono::steady_clock::now();
    const auto last = std::exchange(shader_click_, now);
    if (!select_asset(identity))
    {
        status_ = "Selected asset is unavailable";
        return false;
    }

    materials_.close();
    if (previous == selected_ && now - last <= std::chrono::milliseconds{500})
    {
        shader_click_ = {};
        if (!open_code(selected_))
        {
            status_ = "Cannot open source";
            return false;
        }
    }

    return true;
}
} // namespace atlas::editor
