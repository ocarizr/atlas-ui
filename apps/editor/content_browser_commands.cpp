/** @file @brief Content Browser folder selection and staged import commands. */
#include "asset_panel.hpp"
#include "editor_text_field.hpp"
#include <algorithm>
#include <initializer_list>
#include <utility>

namespace atlas::editor
{
/// @brief Both project script roots share one catalog asset type.
std::optional<assets::asset_type> content_root_type(std::string_view key)
{
    if (key == "application_script")
    {
        return assets::asset_type::script;
    }

    const auto type = assets::try_parse_type(key);
    if (!type.has_value())
    {
        return {};
    }

    return *type.value_if();
}

/// @brief Check which extensions the type root accepts.
bool supports_content_source(assets::asset_type type, const std::filesystem::path& path)
{
    const auto suffix = path.extension().u8string();
    const auto extension = fold_content_name(std::string{suffix.begin(), suffix.end()});
    const auto one_of = [&](std::initializer_list<std::string_view> supported)
    {
        return std::ranges::find(supported, extension) != supported.end();
    };
    using enum assets::asset_type;
    switch (type)
    {
        case script:
            return extension == ".lua";
        case texture:
            return one_of({".png", ".jpg", ".jpeg", ".bmp"});
        case shader:
            return extension == ".hlsl";
        case video:
            return extension == ".webm";
        case audio:
            return one_of({".opus", ".webm"});
        default:
            return extension == ".xml";
    }
}

/// @brief Stage the destination and reject collisions before acquisition.
std::optional<asset_transfer> plan_content_import(const asset_repository& repository,
                                                  std::string_view folder,
                                                  const std::filesystem::path& source)
{
    if (folder.empty())
    {
        return {};
    }

    const auto slash = folder.find('/');
    const auto root = folder.substr(0, slash);
    const auto type = content_root_type(root);
    if (!type || !supports_content_source(*type, source))
    {
        return {};
    }

    const auto filename = source.filename().generic_u8string();
    auto relative = slash == std::string_view::npos ? std::string{}
                                                    : std::string{folder.substr(slash + 1)} + "/";
    relative.append(filename.begin(), filename.end());
    asset_transfer request{source, {std::string{root}, std::move(relative)}, *type};
    const auto target = repository.locate(request.target);
    std::error_code error;
    if (target.empty())
    {
        return {};
    }

    const bool exists = std::filesystem::exists(target, error);
    if (error)
    {
        return {};
    }

    if (exists)
    {
        if (!std::filesystem::equivalent(source, target, error) || error ||
            std::ranges::any_of(repository.snapshot().document().records,
                                [&](const auto& item)
                                {
                                    return fold_content_name(item.source.path) ==
                                               fold_content_name(request.target.path) &&
                                           item.source.root == request.target.root;
                                }))
        {
            return {};
        }

        request.copy = false;
    }

    return request;
}

/// @brief Replace the compiled filters after a query edit.
void asset_panel::change_content_query()
{
    content_page_ = 0;
    content_query_ = parse_content_query(dock_query_.value());
}

/// @brief Open the picker only for an explicit import inside a typed folder.
void asset_panel::prepare_content_import()
{
    menu_ = content_menu::closed;
    if (folder_.empty())
    {
        status_ = "Open a type folder to choose an import destination";
        return;
    }

    const auto directory = locate_content_folder(root_, folder_, repository_.project_layout());
    if (directory.empty())
    {
        status_ = "Unavailable import folder";
        return;
    }

    if (const auto source = choose_asset_file(directory, false))
    {
        auto request = plan_content_import(repository_, folder_, *source);
        if (!request)
        {
            status_ = "Unsupported source or occupied destination";
            return;
        }

        auto destination = repository_.locate(request->target);
        import_.emplace(staged_import{std::move(*request), std::move(destination)});
    }
}

/// @brief The catalog validates the complete locator before either source or metadata is written.
void asset_panel::confirm_shader_creation(std::string_view draft_name)
{
    auto name = std::string{draft_name};
    constexpr std::string_view valid_characters =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-";
    if (name.empty() || name.ends_with('.') ||
        name.find_first_not_of(valid_characters) != std::string::npos)
    {
        status_ = "Enter a shader name using letters, digits, dots, _ or -";
        return;
    }

    if (!fold_content_name(name).ends_with(".hlsl"))
    {
        name += ".hlsl";
    }

    const auto separator = folder_.find('/');
    const auto path =
        separator == std::string::npos ? name : folder_.substr(separator + 1) + "/" + name;
    const auto shader = create_material_shader(repository_, {"shader", path});
    if (!shader)
    {
        status_ = "Could not create shader";
        return;
    }

    selected_ = shader;
    shader_name_.reset();
    files_.reset();
    content_page_ = 0;
    status_ = "Created shader " + name;
}

/// @brief Keep folder navigation and imports out of the active creation form.
bool asset_panel::shader_creation_command(std::string_view command)
{
    if (shader_name_)
    {
        if (command == "confirm-shader")
        {
            confirm_shader_creation(shader_name_->value());
        }
        else if (command == "cancel-shader")
        {
            shader_name_.reset();
            status_.clear();
        }

        return true;
    }

    if (command != "create-shader")
    {
        return false;
    }

    if (repository_.busy() || import_ || (folder_ != "shader" && !folder_.starts_with("shader/")))
    {
        status_ = "Open a shader folder before creating a shader";
        return true;
    }

    menu_ = content_menu::closed;
    status_.clear();
    shader_name_ = input::text_entry::bounded<255 - std::string_view{".hlsl"}.size()>();
    return true;
}

/// @brief Keep the prior filter in effect when a generated query exceeds the field limit.
void asset_panel::replace_content_query(std::string_view value)
{
    if (admit_field(dock_query_.begin(value), status_))
    {
        change_content_query();
    }
}

/// @brief Dispatch navigation, filter changes, and staged import actions.
void asset_panel::content_command(std::string_view command)
{
    if (shader_creation_command(command))
    {
        return;
    }

    if (command == "add" || command == "filters")
    {
        const auto next = command == "add" ? content_menu::add : content_menu::filters;
        menu_ = menu_ == next ? content_menu::closed : next;
        filter_page_ = 0;
    }
    else if (command == "filter-page")
    {
        ++filter_page_;
    }
    else if (command == "next")
    {
        ++content_page_;
    }
    else if (command == "dismiss-status")
    {
        status_.clear();
    }
    else if (command == "clear-query" || command == "clear-names")
    {
        replace_content_query(command == "clear-query" ? std::string{}
                                                       : content_query_.without_names());
    }
    else if (command.starts_with("folder:"))
    {
        open_folder(command.substr(7));
    }
    else if (command.starts_with("type:"))
    {
        const auto parsed = assets::try_parse_type(command.substr(5));
        if (!parsed.has_value())
        {
            status_ = "Unknown asset type";
            return;
        }

        const auto type = *parsed.value_if();
        replace_content_query(content_query_.with_type_toggled(type));
    }
    else if (command == "pick-import")
    {
        prepare_content_import();
    }
    else if (command == "create-material")
    {
        if (repository_.busy() || import_ ||
            (folder_ != "material" && !folder_.starts_with("material/")))
        {
            status_ = "Open a material folder before creating a material";
            return;
        }

        menu_ = content_menu::closed;
        materials_.begin(folder_ == "material" ? std::string{} : folder_.substr(9));
    }
    else if (command == "confirm-import" && import_)
    {
        auto request = std::move(import_->request);
        import_.reset();
        auto path = request.target.root + "/" + request.target.path;
        if (!repository_.begin(std::move(request)))
        {
            status_ = "Cannot start import";
            return;
        }

        active_import_ = std::move(path);
        status_ = "Importing " + active_import_;
    }
    else if (command == "cancel-import")
    {
        import_.reset();
        if (!active_import_.empty())
        {
            repository_.cancel();
        }

        status_ = "Import canceled";
    }
    else if (command == "move")
    {
        if (!transfer(control_kind::assets_move))
        {
            status_ = "Move rejected";
            return;
        }

        status_.clear();
    }
}

/// @brief Verify that the requested content folder is reachable from the current selection.
void asset_panel::open_folder(std::string_view destination)
{

    if (!destination.empty() && destination != folder_ &&
        !content_in_folder(folder_, destination) &&
        (!files_ || !std::ranges::any_of(files_->entries,
                                         [destination](const auto& entry)
                                         {
                                             return entry.directory && entry.path == destination;
                                         })))
    {
        status_ = "Content Browser folder is unavailable";
        return;
    }

    folder_ = destination;
    files_.reset();
    selected_.reset();
    content_page_ = 0;
    status_.clear();
}
} // namespace atlas::editor
