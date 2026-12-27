/** @file @brief Project catalog acquisition and typed source preflight. */
#include "project_assets.hpp"
#include <atlas/jobs/execution.hpp>
#include <atlas/streaming/bootstrap.hpp>
#include <set>

namespace atlas::application
{
/// @brief Stream the bounded catalog XML for the selected project.
std::optional<assets::catalog> read_project_catalog(const project_descriptor& project,
                                                    jobs::job_system& jobs,
                                                    const diagnostics::services& sinks)
{
    if (!jobs::is_coordinator_thread())
    {
        return std::nullopt;
    }

    const auto path = project.catalog();
    if (!path)
    {
        return std::nullopt;
    }

    const streaming::file_snapshot source{*path};
    const streaming::streamer_limits limits;
    if (!source.valid() || !source.size() || source.size() > limits.max_read_bytes)
    {
        return std::nullopt;
    }

    streaming::asset_streamer storage{jobs, {{"project_catalog", source}}, limits, {}, sinks};
    if (!storage.valid())
    {
        return std::nullopt;
    }

    const auto acquired = streaming::read_for_setup(
        storage, {"project_catalog", 0, static_cast<std::size_t>(source.size())});
    if (!acquired.has_value() || !source.validate())
    {
        diagnostics::write(sinks, diagnostics::log_level::error, "storage",
                           "Could not read the registered catalog");
        return std::nullopt;
    }

    const auto& bytes = *acquired.value_if();
    const std::string_view xml{reinterpret_cast<const char*>(bytes->data()), bytes->size()};
    auto catalog = assets::try_read_xml({xml}, sinks);
    if (!catalog.has_value())
    {
        return std::nullopt;
    }

    return std::move(*catalog.value_if());
}

/// @brief Validate source ownership and prepare the immutable read mount.
std::optional<streaming::storage_mount> prepare_project_mount(const project_descriptor& project,
                                                              const assets::catalog& catalog,
                                                              const diagnostics::services& sinks)
{
    std::set<std::string, std::less<>> used_roots;
    for (const auto& record : catalog.document().records)
    {
        const auto& source = record.source;
        const auto type = record.reference.type;
        const auto formatted = assets::try_format_type(type);
        if (!formatted.has_value() ||
            (source.root != *formatted.value_if() &&
             !(type == assets::asset_type::script && source.root == "application_script")))
        {
            return std::nullopt;
        }

        const auto* root = project.source_root(source.root);
        if (!root || !authorize_project_source(project, source.root, *root / source.path))
        {
            return std::nullopt;
        }

        used_roots.insert(source.root);
    }

    std::vector<streaming::source_root> roots;
    roots.reserve(used_roots.size());
    for (const auto& key : used_roots)
    {
        roots.push_back({key, *project.source_root(key)});
    }

    return streaming::prepare_loose_mount(catalog, roots, sinks);
}
} // namespace atlas::application
