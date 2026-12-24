/** @file @brief Authorized typed roots, atomic catalog replacement and source-copy ownership. */
#include "asset_files.hpp"
#include "asset_acquisition.hpp"
#include "document_file.hpp"
#include "project_assets.hpp"
#include <Windows.h>
#include <algorithm>
#include <atlas/diagnostics/instrumentation.hpp>
#include <random>

namespace atlas::editor
{
/// @brief Create an Atlas widget Lua handler table within the catalog transaction.
assets::asset_ref save_widget_script(asset_repository& repository,
                                     const assets::source_locator& target,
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
        throw std::invalid_argument("Source changed on disk. Refresh the registered asset first.");
    }

    return bytes;
}

/// @brief Keep the generated b1 layout in the procedural material family.
assets::asset_ref create_material_shader(asset_repository& repository,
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
                       diagnostics::services sinks,
                       std::optional<application::project_descriptor> project = {})
        : root_{std::move(root)}, jobs_{jobs}, sinks_{std::move(sinks)},
          project_{std::move(project)}
    {
    } ///< Composition services outlive accepted reads.

    std::unique_ptr<asset_read> read(const std::filesystem::path& source,
                                     assets::asset_type type) override
    {
        return acquire_editor_asset(source, type, jobs_, sinks_);
    } ///< Explicit external selection grants source acquisition only.

    std::filesystem::path locate(const assets::source_locator& source) const override
    {
        if (project_)
        {
            return application::authorize_project_source(
                *project_, source.root, project_->source_root(source.root) / source.path);
        }

        (void)assets::parse_type(source.root);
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

        write_editor_source(
            project_ ? project_->catalog() : contained({root_, root_ / "catalog.xml"}), bytes);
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
        throw std::invalid_argument("Editor asset origins cannot be links or junctions");
    }

    return std::filesystem::canonical(directory);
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
        (void)assets::parse_type(key);
    }

    auto typed =
        contained({origin, project ? project->source_root(key) : origin / content_file_path(key)});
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
content_listing list_editor_content(const std::filesystem::path& directory, std::string_view folder,
                                    const application::project_descriptor* project)
{
    const auto root = content_origin(project ? project->root() : directory);
    content_listing result;
    constexpr std::size_t entry_limit = 4096;
    std::size_t inspected = 0;
    const auto append_tree = [&](const auto& start, std::string_view key)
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

            const auto relative = current->path().lexically_relative(start).generic_u8string();
            result.entries.push_back(
                {std::string{key} + "/" + std::string{relative.begin(), relative.end()},
                 current->is_directory()});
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
            (void)contained({root, type.directory});
            result.entries.push_back({type.key, true});
        }

        for (const auto& type : roots)
        {
            append_tree(contained({root, type.directory}), type.key);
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

/// @brief Validate existing project storage before provisioning any authoring directories.
std::unique_ptr<asset_repository>
open_asset_repository(const application::project_descriptor& project, jobs::job_system& jobs,
                      const diagnostics::services& sinks)
{
    const bool exists = document_exists(project.catalog());
    auto initial =
        exists ? application::read_project_catalog(project, jobs, sinks) : empty_catalog();
    (void)application::prepare_project_mount(project, initial, sinks);
    auto storage = std::make_shared<native_asset_store>(project.root(), jobs, sinks, project);
    auto repository = std::make_unique<asset_repository>(initial, storage, sinks);
    for (const auto& [key, path] : project.source_roots())
    {
        std::filesystem::create_directories(
            application::authorize_project_path(project.root(), path));
    }

    if (!exists)
    {
        storage->publish(initial);
    }

    return repository;
}

namespace
{
/// @brief Resolve a standalone asset root through the loose-source boundary.
streaming::storage_mount prepare_editor_mount(const assets::catalog& catalog,
                                              const std::filesystem::path& root,
                                              const diagnostics::services& sinks)
{
    const auto origin = std::filesystem::canonical(root);
    auto roots = source_roots(origin);
    for (auto& type : roots)
    {
        type.directory = contained({origin, type.directory});
    }

    return streaming::prepare_loose_mount(catalog, roots, sinks);
}

/// @brief Rebind only open unsaved UI sources to an immutable, in-memory streamer backing.
assets::catalog snapshot_drafts(const asset_repository& repository, const assets::catalog& saved,
                                streaming::storage_mount& mount, const ui_draft_lookup& drafts)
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
        if (route == mount.routes.end())
        {
            throw std::logic_error("Missing source for Flow UI draft snapshot");
        }

        mount.sources.at(route->backing) = streaming::memory_asset{
            std::make_shared<const streaming::asset_bytes>(bytes.begin(), bytes.end())};
        record.byte_size = bytes.size();
        record.source_hash.clear();
        changed = true;
    }

    return changed ? assets::catalog::compile(std::move(catalog)) : saved;
}
} // namespace

/// @brief Every view retains its immutable mount independently of later catalog edits.
std::shared_ptr<streaming::catalog_streamer> mount_editor_assets(const assets::catalog& catalog,
                                                                 const std::filesystem::path& root,
                                                                 jobs::job_system& jobs,
                                                                 const diagnostics::services& sinks)
{
    return std::make_shared<streaming::catalog_streamer>(
        jobs, catalog, prepare_editor_mount(catalog, root, sinks), streaming::streamer_limits{},
        nullptr, sinks);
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
    const auto catalog = drafts ? snapshot_drafts(repository, snapshot, mount, drafts) : snapshot;
    return std::make_shared<streaming::catalog_streamer>(
        jobs, catalog, std::move(mount), streaming::streamer_limits{}, nullptr, sinks);
}
} // namespace atlas::editor
