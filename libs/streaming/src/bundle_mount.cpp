/** @file @brief Validate authorized file generations before publishing a package catalog. */
#include "bundle_manifest.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>
#include <atlas/jobs/execution.hpp>
#include <atlas/streaming/bootstrap.hpp>

namespace atlas::streaming
{
namespace
{
/// @brief Resolve a regular file strictly below an authorized canonical root.
std::filesystem::path member_path(const std::filesystem::path& root,
                                  const std::filesystem::path& relative)
{
    if (relative.empty() || relative.has_root_path() ||
        std::ranges::find(relative, std::filesystem::path{".."}) != relative.end())
    {
        return {};
    }

    std::error_code error;
    auto path = std::filesystem::canonical(root / relative, error);
    const auto [base, child] = std::mismatch(root.begin(), root.end(), path.begin(), path.end());
    if (error || base != root.end() || child == path.end() ||
        !std::filesystem::is_regular_file(path, error))
    {
        return {};
    }

    return path;
}

} // namespace

} // namespace atlas::streaming

namespace atlas::streaming::detail
{
namespace
{
/// @brief Read only the authorized manifest with a separate bounded startup budget.
std::optional<bundle_index> load_manifest(std::string_view& error, jobs::job_system& jobs,
                                          const file_snapshot& manifest, const bundle_mount& mount,
                                          const streamer_limits& limits,
                                          const diagnostics::services& sinks)
{
    if (!(manifest.valid() && manifest.size() >= manifest_header_bytes &&
          manifest.size() <= mount.max_manifest_bytes))
    {
        return {};
    }

    const auto size = static_cast<std::size_t>(manifest.size());
    asset_streamer storage{jobs,
                           {{"manifest", manifest}},
                           {.max_read_bytes = size, .max_resident_bytes = size},
                           {},
                           sinks};
    const auto acquired = read_for_setup(storage, {"manifest", 0, size});
    if (!(acquired.has_value()))
    {
        return {};
    }

    return parse_manifest(error, **acquired.value_if(), limits.max_bundle_temporary_bytes, mount);
}

/// @brief Capture every generation before reading any headers, then check every captured extent.
bool load_members(std::string_view& error, jobs::job_system& jobs, bundle_index& index,
                  const std::filesystem::path& root, const diagnostics::services& sinks)
{
    auto& sources = index.package.sources;
    sources.reserve(index.members.size());
    for (std::size_t slot = 0; slot < index.members.size(); ++slot)
    {
        auto name = member_name(slot + 1);
        file_snapshot member{member_path(root, name)};
        if (!member.valid() || member.size() != index.members[slot].size)
        {
            return {};
        }

        sources.emplace(std::move(name), std::move(member));
    }

    // Distinct IDs in the checked headers also rule out aliases of a member.
    asset_streamer storage{jobs, sources, {.max_read_bytes = bundle_header_bytes}, {}, sinks};
    for (std::size_t slot = 0; slot < index.members.size(); ++slot)
    {
        const auto name = member_name(slot + 1);
        const auto header = read_for_setup(storage, {name, 0, bundle_header_bytes});
        if (!header.has_value())
        {
            diagnostics::write(sinks, diagnostics::log_level::error, "streaming",
                               "Failed to acquire bundle member header");
            return false;
        }

        if (!validate_member(error, **header.value_if(), index, slot))
        {
            return false;
        }
    }

    for (const auto& entry : sources)
    {
        if (!std::get<file_snapshot>(entry.second).validate())
        {
            return false;
        }
    }

    return true;
}
} // namespace

/// @brief Read metadata through the existing backend and publish only a complete candidate.
std::optional<bundle_package> load_bundle_package(std::string_view& error, jobs::job_system& jobs,
                                                  const bundle_mount& mount, streamer_limits limits,
                                                  const diagnostics::services& sinks)
{
    diagnostics::operation_measurement scope{sinks, {"catalog.mount_bundle", "streaming.setup"}};
    if (!(jobs::is_coordinator_thread() && mount.directory.is_absolute() &&
          mount.max_manifest_bytes && mount.max_manifest_bytes <= manifest_byte_limit &&
          limits.max_bundle_temporary_bytes))
    {
        scope.fail();
        return {};
    }

    std::error_code ec;
    const auto root = std::filesystem::canonical(mount.directory, ec);
    if (ec)
    {
        scope.fail();
        return {};
    }

    const file_snapshot manifest{member_path(root, mount.manifest)};
    auto index = load_manifest(error, jobs, manifest, mount, limits, sinks);
    if (!(index && load_members(error, jobs, *index, root, sinks)))
    {
        scope.fail();
        return {};
    }

    if (!(manifest.validate()))
    {
        scope.fail();
        return {};
    }

    return std::move(index->package);
}
} // namespace atlas::streaming::detail
