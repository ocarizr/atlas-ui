/** @file @brief Owner-only file selection, catalog edits and typed document assignment. */
#include "asset_panel.hpp"
#include <algorithm>
#include <atlas/ui_renderer/paint_renderer.hpp>

namespace atlas::editor
{
namespace
{
/// @brief Both fixed material families share a pixel entry but require different bindings.
void validate_shader(std::span<const std::uint8_t> bytes)
{
    const std::string_view source{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    try
    {
        (void)ui_renderer::reflect_material_parameters({1, ui::material_kind::shape, source});
    }
    catch (const std::invalid_argument&)
    {
        (void)ui_renderer::reflect_material_parameters({1, ui::material_kind::texture, source});
    }
}
} // namespace

/// @brief Resolve the workspace and registered locator at invocation time.
void asset_panel::open_code(std::optional<assets::asset_ref> source) const
{
    const auto* project = repository_.project_layout();
    if (!project)
    {
        throw std::invalid_argument("Open an external Atlas project to use its VS Code workspace");
    }

    std::vector paths{application::authorize_project_path(
        project->root(), project->root() / "project.code-workspace")};
    if (!std::filesystem::is_regular_file(paths.front()))
    {
        throw std::invalid_argument("Add project.code-workspace to the Atlas project folder");
    }

    if (source)
    {
        if (source->type != assets::asset_type::shader &&
            source->type != assets::asset_type::script)
        {
            throw std::invalid_argument("Open source requires a shader or Lua asset");
        }

        const auto records = catalog_records();
        const auto record = std::ranges::find(records, *source, &assets::asset_record::reference);
        if (record == records.end())
        {
            throw std::invalid_argument("The source asset is no longer registered");
        }

        const auto path = repository_.locate(record->source);
        const auto status = std::filesystem::status(path);
        constexpr auto write = std::filesystem::perms::owner_write |
                               std::filesystem::perms::group_write |
                               std::filesystem::perms::others_write;
        if (!std::filesystem::is_regular_file(status) ||
            (status.permissions() & write) == std::filesystem::perms::none)
        {
            throw std::invalid_argument("Source is missing or read-only: " + record->source.path);
        }

        paths.push_back(path);
    }

    launch_code_(paths);
}

/// @brief Look up the stable ID in the current catalog, never a dragged path or selected row.
void asset_panel::drop(assets::asset_id identity, std::string_view target,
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
        throw std::invalid_argument("Asset drop identity is unavailable");
    }

    document.assign_asset(found->reference, mount_editor_assets(repository_, root_, jobs, sinks),
                          target);
}

/// @brief The repository validates the destination before accepting the selected source.
void asset_panel::transfer(control_kind kind)
{
    std::optional<assets::asset_ref> ref;
    if (kind != control_kind::assets_import)
    {
        ref = selected();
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

        repository_.begin(std::move(request));
        refreshing_shader_ = shader;
        return;
    }

    const auto type = ref ? ref->type : type_;
    const auto records = catalog_records();
    const auto existing =
        ref ? std::ranges::find(records, *ref, &assets::asset_record::reference) : records.end();
    auto key =
        existing == records.end() ? std::string{assets::format_type(type)} : existing->source.root;
    const auto* project = repository_.project_layout();
    auto directory = project ? project->source_root(key) : root_ / key;
    const auto source = choose_asset_file(directory, kind == control_kind::assets_move);
    if (!source)
    {
        return;
    }

    if (project && type == assets::asset_type::script && !ref)
    {
        const auto& application_root = project->source_root("application_script");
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
            throw std::invalid_argument("Move destinations must be inside the asset type root");
        }

        const auto& current_records = repository_.snapshot().document().records;
        const auto found =
            std::ranges::find(current_records, *ref, &assets::asset_record::reference);
        request.source = repository_.locate(found->source);
        request.copy = true;
    }

    repository_.begin(std::move(request));
}

/// @brief Return whether metadata changed, keeping document histories as deletion roots.
bool asset_panel::mutate(control_kind kind, document_workspace* documents)
{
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
            const auto found =
                std::ranges::find(records, selected(), &assets::asset_record::reference);
            repository_.configure(selected(), found->settings_version + 1);
            break;
        }
        case control_kind::assets_remove:
            if (documents && documents->references_asset(selected()))
            {
                throw std::invalid_argument(
                    "Asset is referenced by an open document or its history");
            }
            repository_.remove(selected());
            selected_.reset();
            break;
        default:
            return false;
    }

    return true;
}

/// @brief Resolve selection by persistent ID across all visible asset types.
void asset_panel::select_asset(std::string_view identity)
{
    const auto id = assets::parse_id(identity);
    const auto records = catalog_records();
    const auto found = std::ranges::find(records, id,
                                         [](const auto& row)
                                         {
                                             return row.reference.id;
                                         });
    if (found == records.end())
    {
        throw std::out_of_range("Selected asset is unavailable");
    }

    selected_ = found->reference;
}

/// @brief Commands are evaluated after event dispatch, using the currently selected stable ID.
bool asset_panel::execute(const control_action& action, document_workspace* documents,
                          jobs::job_system& jobs, const diagnostics::services& sinks)
{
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
            try
            {
                content_command(action.target);
            }
            catch (const std::exception& error)
            {
                status_ = error.what();
                diagnostics::write(sinks, diagnostics::log_level::warning, "editor.assets",
                                   status_);
            }
            return true;
        case control_kind::assets_select:
            select_asset(action.target);
            break;
        case control_kind::assets_import:
        case control_kind::assets_move:
        case control_kind::assets_relink:
        case control_kind::assets_refresh:
            transfer(action.kind);
            break;
        case control_kind::assets_cancel:
            repository_.cancel();
            refreshing_shader_ = false;
            break;
        case control_kind::assets_undo:
        case control_kind::assets_redo:
        case control_kind::assets_settings:
        case control_kind::assets_remove:
            if (mutate(action.kind, documents) && documents)
            {
                documents->refresh_assets(mount_editor_assets(repository_, root_, jobs, sinks));
            }
            break;
        case control_kind::assets_next:
            ++page_;
            break;
        case control_kind::assets_assign:
            if (!documents)
            {
                throw std::logic_error("No editable document workspace");
            }
            documents->active().assign_asset(selected(),
                                             mount_editor_assets(repository_, root_, jobs, sinks));
            break;
        case control_kind::assets_open:
        {
            if (!action.target.empty())
            {
                select_asset(action.target);
            }

            const auto ref = selected();
            if (ref.type == assets::asset_type::shader)
            {
                open_code(ref);
                break;
            }

            if (!documents || !assets::is_ui(ref.type))
            {
                throw std::invalid_argument("Open requires a UI asset and document workspace");
            }

            const auto& records = repository_.snapshot().document().records;
            const auto found = std::ranges::find(records, ref, &assets::asset_record::reference);
            (void)documents->open(repository_.locate(found->source),
                                  mount_editor_assets(repository_, root_, jobs, sinks));
            break;
        }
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
} // namespace atlas::editor
