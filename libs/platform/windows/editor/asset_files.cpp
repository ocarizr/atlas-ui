/** @file @brief Authorized typed roots, atomic catalog replacement and source-copy ownership. */
#include "asset_files.hpp"
#include "asset_acquisition.hpp"
#include "document_file.hpp"
#include "project_assets.hpp"
#include <Windows.h>
#include <algorithm>
#include <atlas/diagnostics/services.hpp>
#include <random>

namespace atlas::editor
{
/// @brief Create an Atlas widget Lua handler table within the catalog transaction.
std::optional<assets::asset_ref>
save_widget_script(asset_repository& repository, const assets::source_locator& target,
                   const asset_repository::authored_publication& publish)
{
    constexpr std::string_view script = "-- Add widget Event handlers to this table.\nreturn {}\n";
    const auto bytes = std::make_shared<const streaming::asset_bytes>(script.begin(), script.end());
    return repository.write_authored(target, assets::asset_type::script,
                                     {bytes, {}, asset_source_hash(*bytes)}, {}, publish);
}

/// @brief Stream the current source and verify its accepted fingerprint.
std::string read_registered_source(const asset_repository& repository,
                                   const assets::asset_record& asset, jobs::job_system& jobs,
                                   const diagnostics::services& sinks)
{
    auto bytes = read_editor_source(repository.locate(asset.source), jobs, sinks);
    if (!asset.source_hash.empty() &&
        asset.source_hash !=
            asset_source_hash({reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()}))
    {
        return {};
    }

    return bytes;
}

/// @brief Keep the generated b1 layout in the procedural material family.
std::optional<assets::asset_ref> create_material_shader(asset_repository& repository,
                                                        const assets::source_locator& target)
{
    // Atlas supplies the vertex shader and calls atlas_material for each pixel of the UI quad.
    constexpr std::string_view source = R"(// Atlas UI procedural (shape) material
cbuffer material : register(b1)
{
    float4 corners;      // Radii: top-left, top-right, bottom-left, bottom-right
    float4 shape;        // Bevel, scale, morph, outline
    float4 effects;      // Glow, reveal, gradient, phase
    float4 composition; // Union, then three reserved lanes
};

float4 atlas_material(float4 color, float2 uv)
{
    float brightness = lerp(0.25, 0.9, saturate(uv.x + composition.x));
    return float4(color.rgb * brightness, color.a);
}
)";
    const auto bytes = std::make_shared<const streaming::asset_bytes>(source.begin(), source.end());
    return repository.write_authored(target, assets::asset_type::shader,
                                     {bytes, {}, asset_source_hash(*bytes)});
}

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
    if (boundary.root.empty() || boundary.candidate.empty() || reparse_point(boundary.root))
    {
        return {};
    }

    if (boundary.candidate == boundary.root)
    {
        return boundary.root;
    }

    const auto relative = boundary.candidate.lexically_relative(boundary.root);
    if (relative.empty() || relative.is_absolute())
    {
        return {};
    }

    auto path = boundary.root;
    for (const auto& part : relative)
    {
        const auto& name = part.native();
        if (name.empty() || name.ends_with(L'.') || name.ends_with(L' ') ||
            name.find(L':') != std::wstring::npos)
        {
            return {};
        }

        path /= part;
        if (reparse_point(path))
        {
            return {};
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
                       diagnostics::services sinks,
                       std::optional<application::project_descriptor> project = {})
        : root_{std::move(root)}, jobs_{jobs}, sinks_{std::move(sinks)},
          project_{std::move(project)}
    {
    } ///< Composition services outlive accepted reads.

    std::unique_ptr<asset_read> read(const asset_transfer& request) override
    {
        std::filesystem::path destination;
        if (request.copy)
        {
            destination = locate(request.target);
            if (destination.empty())
            {
                return {};
            }

            std::error_code error;
            std::filesystem::create_directories(destination.parent_path(), error);
            if (error || locate(request.target) != destination)
            {
                return {};
            }
        }

        return acquire_editor_asset(request.source, request.type, jobs_, sinks_, request.limits,
                                    std::move(destination),
                                    static_cast<bool>(request.validate_candidate));
    } ///< Explicit external selection grants source acquisition only.

    std::filesystem::path locate(const assets::source_locator& source) const override
    {
        if (project_)
        {
            const auto* origin = project_->source_root(source.root);
            if (!origin)
            {
                return {};
            }

            return application::authorize_project_source(*project_, source.root,
                                                         *origin / source.path)
                .value_or(std::filesystem::path{});
        }

        if (!assets::try_parse_type(source.root).has_value())
        {
            return {};
        }

        const auto typed_root = contained({root_, root_ / source.root});
        return contained({typed_root, typed_root / std::filesystem::path{source.path}});
    } ///< Directory links are resolved before source access.

    /// @brief Expose the validated project mapping when the store owns an external project.
    const application::project_descriptor* project_layout() const noexcept override
    {
        return project_ ? &*project_ : nullptr;
    }

    bool exists(const assets::source_locator& source) const override
    {
        std::error_code error;
        return std::filesystem::is_regular_file(locate(source), error);
    } ///< No content acquisition is performed for list rows.

    bool create(const assets::source_locator& target, std::span<const std::uint8_t> bytes) override
    {
        const auto path = locate(target);
        std::error_code error;
        if (path.empty())
        {
            return false;
        }

        std::filesystem::create_directories(path.parent_path(), error);
        if (error || locate(target) != path)
        {
            return false;
        }

        return write_editor_source(
            path, {reinterpret_cast<const char*>(bytes.data()), bytes.size()}, false);
    } ///< A transaction owns only a newly created source.

    bool rollback(const assets::source_locator& target) override
    {
        const auto path = locate(target);
        return !path.empty() && remove_document(path);
    } ///< Called only after a successful private create.

    bool publish(const assets::catalog& snapshot) override
    {
        const auto bytes = assets::try_write_xml(snapshot, sinks_);
        if (!bytes.has_value() || bytes.value_if()->size() > std::size_t{4} * 1024 * 1024)
        {
            return false;
        }

        const auto path = project_ ? project_->catalog().value_or(std::filesystem::path{})
                                   : contained({root_, root_ / "catalog.xml"});
        return !path.empty() && write_editor_source(path, *bytes.value_if());
    } ///< Single-file atomic publication is the durable transaction commit.
  private:
    std::filesystem::path root_;  ///< Canonical origin independent of the current directory.
    jobs::job_system& jobs_;      ///< Application's one worker pool.
    diagnostics::services sinks_; ///< Logs and profiling are injected.
    std::optional<application::project_descriptor>
        project_; ///< Optional descriptor that defines the store's source and catalog paths.
};

/// @brief Name the logical catalog roots and their physical directories.
std::vector<streaming::source_root>
source_roots(const std::filesystem::path& root,
             const application::project_descriptor* project = nullptr)
{
    std::vector<streaming::source_root> output;
    if (project)
    {
        for (const auto& [key, directory] : project->source_roots())
        {
            output.push_back({key, directory});
        }

        return output;
    }

    for (unsigned value = 0; value <= static_cast<unsigned>(assets::asset_type::palette); ++value)
    {
        const auto type = static_cast<assets::asset_type>(value);
        const auto name = std::string{assets::format_type(type)};
        output.push_back({name, root / name});
    }

    return output;
}

/// @brief Canonicalize the selected origin without following a link at that path.
std::filesystem::path content_origin(const std::filesystem::path& directory)
{
    if (reparse_point(directory))
    {
        return {};
    }

    std::error_code error;
    return std::filesystem::canonical(directory, error);
}

/// @brief Resolve a logical browser scope within a single authorized type root.
std::filesystem::path resolve_content_folder(const std::filesystem::path& origin,
                                             std::string_view folder,
                                             const application::project_descriptor* project)
{
    const auto slash = folder.find('/');
    const auto key = folder.substr(0, slash);
    if (!project)
    {
        if (!assets::try_parse_type(key).has_value())
        {
            return {};
        }
    }

    const auto* base = project ? project->source_root(key) : nullptr;
    if (project && !base)
    {
        return {};
    }

    auto typed = contained({origin, base ? *base : origin / content_file_path(key)});
    if (slash == std::string_view::npos)
    {
        return typed;
    }

    return contained({typed, typed / content_file_path(folder.substr(slash + 1))});
}
} // namespace

/// @brief Resolve the directory used by the native picker for the active browser folder.
std::filesystem::path locate_content_folder(const std::filesystem::path& directory,
                                            std::string_view folder,
                                            const application::project_descriptor* project)
{
    return resolve_content_folder(content_origin(project ? project->root() : directory), folder,
                                  project);
}

/// @brief Scan authorized physical directories and emit logical catalog paths.
std::optional<content_listing> list_editor_content(const std::filesystem::path& directory,
                                                   std::string_view folder,
                                                   const application::project_descriptor* project)
{
    const auto root = content_origin(project ? project->root() : directory);
    if (root.empty())
    {
        return {};
    }

    std::error_code error;
    content_listing result;
    constexpr std::size_t entry_limit = 4096;
    std::size_t inspected = 0;
    const auto append_tree = [&](const auto& start, std::string_view key)
    {
        if (start.empty())
        {
            error = std::make_error_code(std::errc::invalid_argument);
            return;
        }

        if (!std::filesystem::is_directory(start, error))
        {
            return;
        }

        auto current = std::filesystem::recursive_directory_iterator{start, error};
        const auto end = std::filesystem::recursive_directory_iterator{};
        for (; !error && current != end; current.increment(error))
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

            const auto relative = current->path().lexically_relative(start).generic_u8string();
            result.entries.push_back(
                {std::string{key} + "/" + std::string{relative.begin(), relative.end()},
                 current->is_directory(error)});
            if (error)
            {
                return;
            }
        }
    };

    if (!folder.empty())
    {
        append_tree(resolve_content_folder(root, folder, project), folder);
    }
    else
    {
        const auto roots = source_roots(root, project);
        for (const auto& type : roots)
        {
            if (contained({root, type.directory}).empty())
            {
                return {};
            }

            result.entries.push_back({type.key, true});
        }

        for (const auto& type : roots)
        {
            append_tree(contained({root, type.directory}), type.key);
            if (error || result.truncated)
            {
                break;
            }
        }
    }

    if (error)
    {
        return {};
    }

    return result;
}

/// @brief Read metadata through streaming and publish a fresh namespace only for a new origin.
std::unique_ptr<asset_repository> open_asset_repository(const std::filesystem::path& directory,
                                                        jobs::job_system& jobs,
                                                        const diagnostics::services& sinks)
{
    diagnostics::operation_measurement scope{sinks, {"editor.assets.open", "editor.assets"}};
    if (reparse_point(directory))
    {
        scope.fail();
        return {};
    }

    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error)
    {
        scope.fail();
        return {};
    }

    const auto root = std::filesystem::canonical(directory, error);
    if (error)
    {
        scope.fail();
        return {};
    }

    const auto metadata = contained({root, root / "catalog.xml"});
    if (metadata.empty())
    {
        scope.fail();
        return {};
    }

    for (const auto& type : source_roots(root))
    {
        if (contained({root, type.directory}).empty())
        {
            scope.fail();
            return {};
        }
    }

    for (const auto& type : source_roots(root))
    {
        std::filesystem::create_directories(type.directory, error);
        if (error)
        {
            scope.fail();
            return {};
        }
    }

    auto storage = std::make_shared<native_asset_store>(root, jobs, sinks);
    const bool exists = document_exists(metadata);
    std::optional<assets::catalog> initial;
    if (exists)
    {
        auto result = assets::try_read_xml({read_editor_source(metadata, jobs, sinks)}, sinks);
        if (!result.has_value())
        {
            scope.fail();
            return {};
        }

        initial = std::move(*result.value_if());
    }
    else
    {
        initial = empty_catalog();
    }

    auto repository = std::make_unique<asset_repository>(*initial, storage, sinks);
    if (!repository->valid() || (!exists && !storage->publish(*initial)))
    {
        scope.fail();
        return {};
    }

    return repository;
}

/// @brief Validate existing project storage before provisioning any authoring directories.
std::unique_ptr<asset_repository>
open_asset_repository(const application::project_descriptor& project, jobs::job_system& jobs,
                      const diagnostics::services& sinks)
{
    const auto path = project.catalog();
    if (!path)
    {
        return {};
    }

    const bool exists = document_exists(*path);
    const auto initial = exists ? application::read_project_catalog(project, jobs, sinks)
                                : std::optional{empty_catalog()};
    if (!initial || !application::prepare_project_mount(project, *initial, sinks))
    {
        return {};
    }

    auto storage = std::make_shared<native_asset_store>(project.root(), jobs, sinks, project);
    auto repository = std::make_unique<asset_repository>(*initial, storage, sinks);
    if (!repository->valid())
    {
        return {};
    }

    for (const auto& [key, origin] : project.source_roots())
    {
        const auto authorized = application::authorize_project_path(project.root(), origin);
        if (!authorized)
        {
            return {};
        }

        std::error_code error;
        std::filesystem::create_directories(*authorized, error);
        if (error)
        {
            return {};
        }
    }

    if (!exists && !storage->publish(*initial))
    {
        return {};
    }

    return repository;
}

namespace
{
/// @brief Resolve a standalone asset root through the loose-source boundary.
std::optional<streaming::storage_mount> prepare_editor_mount(const assets::catalog& catalog,
                                                             const std::filesystem::path& root,
                                                             const diagnostics::services& sinks)
{
    const auto origin = content_origin(root);
    if (origin.empty())
    {
        return {};
    }

    auto roots = source_roots(origin);
    for (auto& type : roots)
    {
        type.directory = contained({origin, type.directory});
        if (type.directory.empty())
        {
            return {};
        }
    }

    return streaming::prepare_loose_mount(catalog, roots, sinks);
}

/// @brief Rebind only open unsaved UI sources to an immutable, in-memory streamer backing.
std::optional<assets::catalog> snapshot_drafts(const asset_repository& repository,
                                               const assets::catalog& saved,
                                               streaming::storage_mount& mount,
                                               const ui_draft_lookup& drafts)
{
    auto catalog = saved.document();
    bool changed = false;
    for (auto& record : catalog.records)
    {
        if (!assets::is_ui(record.reference.type))
        {
            continue;
        }

        const auto* draft = drafts(repository.locate(record.source));
        if (!draft)
        {
            continue;
        }

        const auto bytes = ui_content::write_xml(*draft);
        const auto route =
            std::ranges::find(mount.routes, record.reference, &streaming::asset_route::reference);
        if (bytes.empty() || route == mount.routes.end() || !mount.sources.contains(route->backing))
        {
            return {};
        }

        mount.sources.at(route->backing) = streaming::memory_asset{
            std::make_shared<const streaming::asset_bytes>(bytes.begin(), bytes.end())};
        record.byte_size = bytes.size();
        record.source_hash.clear();
        changed = true;
    }

    if (!changed)
    {
        return saved;
    }

    auto compiled = assets::try_compile(std::move(catalog));
    if (!compiled.has_value())
    {
        return {};
    }

    return std::move(*compiled.value_if());
}
} // namespace

/// @brief Every view retains its immutable mount independently of later catalog edits.
std::shared_ptr<streaming::catalog_streamer> mount_editor_assets(const assets::catalog& catalog,
                                                                 const std::filesystem::path& root,
                                                                 jobs::job_system& jobs,
                                                                 const diagnostics::services& sinks)
{
    auto mount = prepare_editor_mount(catalog, root, sinks);
    if (!mount)
    {
        return {};
    }

    auto storage = std::make_shared<streaming::catalog_streamer>(
        jobs, catalog, std::move(*mount), streaming::streamer_limits{}, nullptr, sinks);
    return storage->valid() ? storage : nullptr;
}

/// @brief Mount the snapshot against its external layout or the standalone root.
std::shared_ptr<streaming::catalog_streamer>
mount_editor_assets(const asset_repository& repository, const std::filesystem::path& legacy_root,
                    jobs::job_system& jobs, const diagnostics::services& sinks,
                    const assets::catalog* candidate, const ui_draft_lookup& drafts)
{
    const auto& snapshot = candidate ? *candidate : repository.snapshot();
    const auto* project = repository.project_layout();
    auto mount = project ? application::prepare_project_mount(*project, snapshot, sinks)
                         : prepare_editor_mount(snapshot, legacy_root, sinks);
    if (!mount)
    {
        return {};
    }

    const auto catalog =
        drafts ? snapshot_drafts(repository, snapshot, *mount, drafts) : std::optional{snapshot};
    if (!catalog)
    {
        return {};
    }

    auto storage = std::make_shared<streaming::catalog_streamer>(
        jobs, *catalog, std::move(*mount), streaming::streamer_limits{}, nullptr, sinks);
    return storage->valid() ? storage : nullptr;
}
} // namespace atlas::editor
