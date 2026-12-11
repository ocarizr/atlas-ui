/** @file @brief Authorized typed roots, atomic catalog replacement and source-copy ownership. */
#include "asset_files.hpp"
#include "asset_acquisition.hpp"
#include "document_file.hpp"
#include <Windows.h>
#include <random>

namespace atlas::editor
{
namespace
{
/// @brief Name both sides of a path authorization request.
struct path_boundary
{
    const std::filesystem::path& root;      ///< Canonical trusted directory.
    const std::filesystem::path& candidate; ///< Path to authorize.
};

/// @brief Identify symbolic links and junctions before walking a source path.
bool reparse_point(const std::filesystem::path& path)
{
    const auto attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

/// @brief Check existing components before following any filesystem aliases.
std::filesystem::path contained(path_boundary boundary)
{
    if (reparse_point(boundary.root))
    {
        throw std::invalid_argument("Editor asset origins cannot traverse links or junctions");
    }

    if (boundary.candidate == boundary.root)
    {
        return boundary.root;
    }

    const auto relative = boundary.candidate.lexically_relative(boundary.root);
    if (relative.empty() || relative.is_absolute())
    {
        throw std::invalid_argument("Editor asset path escapes its authorized root");
    }

    auto path = boundary.root;
    for (const auto& part : relative)
    {
        const auto& name = part.native();
        if (name.empty() || name.ends_with(L'.') || name.ends_with(L' ') ||
            name.find(L':') != std::wstring::npos)
        {
            throw std::invalid_argument("Invalid path inside the editor asset root");
        }

        path /= part;
        if (reparse_point(path))
        {
            throw std::invalid_argument("Editor asset paths cannot traverse links or junctions");
        }
    }

    return path;
}

/// @brief Provision the namespace once; reopening always consumes its persisted identity.
assets::catalog empty_catalog()
{
    std::random_device entropy;
    assets::namespace_id space;
    for (auto& value : space.bytes)
    {
        value = static_cast<std::uint8_t>(entropy());
    }

    space.bytes.front() |= 1;
    return assets::catalog::compile({space});
}

/// @brief Copy-on-write sources keep earlier catalog snapshots recoverable.
class native_asset_store final : public asset_store
{
  public:
    native_asset_store(std::filesystem::path root, jobs::job_system& jobs,
                       diagnostics::services sinks)
        : root_{std::move(root)}, jobs_{jobs}, sinks_{std::move(sinks)}
    {
    } ///< Composition services outlive accepted reads.

    std::unique_ptr<asset_read> read(const std::filesystem::path& source,
                                     assets::asset_type type) override
    {
        return acquire_editor_asset(source, type, jobs_, sinks_);
    } ///< Explicit external selection grants source acquisition only.

    std::filesystem::path locate(const assets::source_locator& source) const override
    {
        (void)assets::parse_type(source.root);
        const auto typed_root = contained({root_, root_ / source.root});
        return contained({typed_root, typed_root / std::filesystem::path{source.path}});
    } ///< Directory links are resolved before source access.

    bool exists(const assets::source_locator& source) const override
    {
        return std::filesystem::is_regular_file(locate(source));
    } ///< No content acquisition is performed for list rows.

    void create(const assets::source_locator& target, std::span<const std::uint8_t> bytes) override
    {
        const auto path = locate(target);
        std::filesystem::create_directories(path.parent_path());
        write_editor_source(locate(target),
                            {reinterpret_cast<const char*>(bytes.data()), bytes.size()}, false);
    } ///< A transaction owns only a newly created source.

    void rollback(const assets::source_locator& target) override
    {
        remove_document(locate(target));
    } ///< Called only after a successful private create.

    void publish(const assets::catalog& snapshot) override
    {
        const auto bytes = assets::write_xml(snapshot, sinks_);
        if (bytes.size() > std::size_t{4} * 1024 * 1024)
        {
            throw std::length_error("Editor catalog exceeds its 4 MiB metadata budget");
        }

        write_editor_source(contained({root_, root_ / "catalog.xml"}), bytes);
    } ///< Single-file atomic publication is the durable transaction commit.
  private:
    std::filesystem::path root_;  ///< Canonical origin independent of the current directory.
    jobs::job_system& jobs_;      ///< Application's one worker pool.
    diagnostics::services sinks_; ///< Logs and profiling are injected.
};

/// @brief The same fixed type vocabulary owns directories for editor authoring and preview.
std::vector<streaming::source_root> source_roots(const std::filesystem::path& root)
{
    std::vector<streaming::source_root> output;
    for (unsigned value = 0; value <= static_cast<unsigned>(assets::asset_type::palette); ++value)
    {
        const auto type = static_cast<assets::asset_type>(value);
        const auto name = std::string{assets::format_type(type)};
        output.push_back({name, root / name});
    }

    return output;
}
} // namespace

/// @brief Only the fixed type roots are browsable under the current origin.
content_listing list_editor_content(const std::filesystem::path& directory, std::string_view folder)
{
    if (reparse_point(directory))
    {
        throw std::invalid_argument("Editor asset origins cannot be links or junctions");
    }

    const auto root = std::filesystem::canonical(directory);
    content_listing result;
    constexpr std::size_t entry_limit = 4096;
    std::size_t inspected = 0;
    const auto append_tree = [&](const auto& start)
    {
        if (!std::filesystem::is_directory(start))
        {
            return;
        }

        auto current = std::filesystem::recursive_directory_iterator{start};
        const auto end = std::filesystem::recursive_directory_iterator{};
        for (; current != end; ++current)
        {
            if (inspected == entry_limit)
            {
                result.truncated = true;
                return;
            }

            ++inspected;
            if (reparse_point(current->path()))
            {
                current.disable_recursion_pending();
                continue;
            }

            const auto relative = current->path().lexically_relative(root).generic_u8string();
            result.entries.push_back(
                {std::string{relative.begin(), relative.end()}, current->is_directory()});
        }
    };

    if (!folder.empty())
    {
        (void)assets::parse_type(folder.substr(0, folder.find('/')));
        append_tree(contained({root, root / content_file_path(folder)}));
    }
    else
    {
        const auto roots = source_roots(root);
        for (const auto& type : roots)
        {
            (void)contained({root, type.directory});
            result.entries.push_back({type.key, true});
        }

        for (const auto& type : roots)
        {
            append_tree(contained({root, type.directory}));
            if (result.truncated)
            {
                break;
            }
        }
    }

    return result;
}

/// @brief Read metadata through streaming and publish a fresh namespace only for a new origin.
std::unique_ptr<asset_repository> open_asset_repository(const std::filesystem::path& directory,
                                                        jobs::job_system& jobs,
                                                        const diagnostics::services& sinks)
{
    const diagnostics::operation_scope scope{sinks, {"editor.assets.open", "editor.assets"}};
    if (reparse_point(directory))
    {
        throw std::invalid_argument("Editor asset origins cannot be links or junctions");
    }

    std::filesystem::create_directories(directory);
    const auto root = std::filesystem::canonical(directory);
    const auto metadata = contained({root, root / "catalog.xml"});
    for (const auto& type : source_roots(root))
    {
        (void)contained({root, type.directory});
    }

    for (const auto& type : source_roots(root))
    {
        std::filesystem::create_directories(type.directory);
    }

    auto storage = std::make_shared<native_asset_store>(root, jobs, sinks);
    const bool exists = document_exists(metadata);
    auto initial = exists ? assets::read_xml({read_editor_source(metadata, jobs, sinks)}, sinks)
                          : empty_catalog();
    if (!exists)
    {
        storage->publish(initial);
    }

    return std::make_unique<asset_repository>(std::move(initial), std::move(storage), sinks);
}

/// @brief Every view retains its immutable mount independently of later catalog edits.
std::shared_ptr<streaming::catalog_streamer> mount_editor_assets(const assets::catalog& catalog,
                                                                 const std::filesystem::path& root,
                                                                 jobs::job_system& jobs,
                                                                 const diagnostics::services& sinks)
{
    const auto origin = std::filesystem::canonical(root);
    auto roots = source_roots(origin);
    for (auto& type : roots)
    {
        type.directory = contained({origin, type.directory});
    }

    return std::make_shared<streaming::catalog_streamer>(
        jobs, catalog, streaming::prepare_loose_mount(catalog, roots, sinks),
        streaming::streamer_limits{}, nullptr, sinks);
}
} // namespace atlas::editor
