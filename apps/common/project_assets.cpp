/** @file @brief Project catalog acquisition and typed source preflight. */
#include "project_assets.hpp"
#include <atlas/jobs/execution.hpp>
#include <atlas/streaming/bootstrap.hpp>
#include <set>

namespace atlas::application
{
/// @brief Stream the bounded catalog XML for the selected project.
assets::catalog read_project_catalog(const project_descriptor& project, jobs::job_system& jobs,
                                     const diagnostics::services& sinks)
{
    jobs::require_coordinator_thread();
    const streaming::file_snapshot source{project.catalog()};
    const streaming::streamer_limits limits;
    if (!source.size() || source.size() > limits.max_read_bytes)
    {
        throw std::invalid_argument("Empty or oversized project catalog");
    }

    streaming::asset_streamer storage{jobs, {{"project_catalog", source}}, limits, {}, sinks};
    const auto bytes = streaming::read_for_setup(
        storage, {"project_catalog", 0, static_cast<std::size_t>(source.size())});
    const std::string_view xml{reinterpret_cast<const char*>(bytes->data()), bytes->size()};
    return assets::read_xml({xml}, sinks);
}

/// @brief Validate source ownership and prepare the immutable read mount.
streaming::storage_mount prepare_project_mount(const project_descriptor& project,
                                               const assets::catalog& catalog,
                                               const diagnostics::services& sinks)
{
    std::set<std::string, std::less<>> used_roots;
    for (const auto& record : catalog.document().records)
    {
        const auto& source = record.source;
        const auto type = record.reference.type;
        if (source.root != assets::format_type(type) &&
            !(type == assets::asset_type::script && source.root == "application_script"))
        {
            throw std::invalid_argument("Catalog source root does not match asset type: " +
                                        source.root);
        }

        const auto& root = project.source_root(source.root);
        (void)authorize_project_source(project, source.root, root / source.path);
        used_roots.insert(source.root);
    }

    std::vector<streaming::source_root> roots;
    roots.reserve(used_roots.size());
    for (const auto& key : used_roots)
    {
        roots.push_back({key, project.source_root(key)});
    }

    return streaming::prepare_loose_mount(catalog, roots, sinks);
}
} // namespace atlas::application
