/** @file @brief Content Browser folder selection and staged import commands. */
#include "asset_panel.hpp"
#include <algorithm>
#include <initializer_list>
#include <utility>

namespace atlas::editor
{
/// @brief Both project script roots share one catalog asset type.
assets::asset_type content_root_type(std::string_view key)
{
    return key == "application_script" ? assets::asset_type::script : assets::parse_type(key);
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
asset_transfer plan_content_import(const asset_repository& repository, std::string_view folder,
                                   const std::filesystem::path& source)
{
    if (folder.empty())
    {
        throw std::invalid_argument("Open a type folder to choose an import destination");
    }

    const auto slash = folder.find('/');
    const auto root = folder.substr(0, slash);
    const auto type = content_root_type(root);
    if (!supports_content_source(type, source))
    {
        throw std::invalid_argument("Unsupported source for the " + std::string{root} + " folder");
    }

    const auto filename = source.filename().generic_u8string();
    auto relative = slash == std::string_view::npos ? std::string{}
                                                    : std::string{folder.substr(slash + 1)} + "/";
    relative.append(filename.begin(), filename.end());
    asset_transfer request{source, {std::string{root}, std::move(relative)}, type};
    const auto target = repository.locate(request.target);
    if (std::filesystem::exists(target))
    {
        if (!std::filesystem::equivalent(source, target) ||
            std::ranges::any_of(repository.snapshot().document().records,
                                [&](const auto& item)
                                {
                                    return fold_content_name(item.source.path) ==
                                               fold_content_name(request.target.path) &&
                                           item.source.root == request.target.root;
                                }))
        {
            throw std::invalid_argument("Asset destination is occupied: " + request.target.path);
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
        throw std::invalid_argument("Open a type folder to choose an import destination");
    }

    const auto directory = locate_content_folder(root_, folder_, repository_.project_layout());
    if (const auto source = choose_asset_file(directory, false))
    {
        auto request = plan_content_import(repository_, folder_, *source);
        auto destination = repository_.locate(request.target);
        import_.emplace(staged_import{std::move(request), std::move(destination)});
    }
}

/// @brief Dispatch navigation, filter changes, and staged import actions.
void asset_panel::content_command(std::string_view command)
{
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
        dock_query_.begin(command == "clear-query" ? std::string{}
                                                   : content_query_.without_names());
        change_content_query();
    }
    else if (command.starts_with("folder:"))
    {
        const auto destination = command.substr(7);
        if (!destination.empty() && destination != folder_ &&
            !content_in_folder(folder_, destination) &&
            (!files_ || !std::ranges::any_of(files_->entries,
                                             [destination](const auto& entry)
                                             {
                                                 return entry.directory &&
                                                        entry.path == destination;
                                             })))
        {
            throw std::invalid_argument("Content Browser folder is unavailable");
        }

        folder_ = destination;
        files_.reset();
        selected_.reset();
        content_page_ = 0;
        status_.clear();
    }
    else if (command.starts_with("type:"))
    {
        const auto type = assets::parse_type(command.substr(5));
        dock_query_.begin(content_query_.with_type_toggled(type));
        change_content_query();
    }
    else if (command == "pick-import")
    {
        prepare_content_import();
    }
    else if (command == "confirm-import" && import_)
    {
        auto request = std::move(import_->request);
        import_.reset();
        auto path = request.target.root + "/" + request.target.path;
        repository_.begin(std::move(request));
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
        transfer(control_kind::assets_move);
        status_.clear();
    }
}
} // namespace atlas::editor
