/** @file @brief Validate authorized file generations before publishing a package catalog. */
#include "bundle_manifest.hpp"
#include <algorithm>

namespace atlas::streaming::detail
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
        throw std::invalid_argument("Invalid relative bundle path");
    }

    std::error_code error;
    const auto path = std::filesystem::canonical(root / relative, error);
    const auto [base, child] = std::mismatch(root.begin(), root.end(), path.begin(), path.end());
    if (error || base != root.end() || child == path.end() ||
        !std::filesystem::is_regular_file(path, error))
    {
        throw std::invalid_argument("Missing or unauthorized bundle file: " + relative.string());
    }

    return path;
}

/// @brief Wait only on the bootstrap coordinator. The worker only hands off owned bytes.
auto read_metadata(asset_streamer& storage, std::string key, std::size_t size)
{
    std::shared_ptr<const asset_bytes> bytes;
    storage
        .read({std::move(key), 0, size},
              [&](read_result result)
              {
                  if (const auto* error = std::get_if<std::exception_ptr>(&result))
                  {
                      std::rethrow_exception(*error);
                  }

                  bytes = std::get<std::shared_ptr<const asset_bytes>>(std::move(result));
              })
        .get();
    return bytes;
}

/// @brief Read only the authorized manifest with a separate bounded startup budget.
bundle_index load_manifest(jobs::job_system& jobs, const file_snapshot& manifest,
                           const bundle_mount& mount, const streamer_limits& limits,
                           const diagnostics::services& sinks)
{
    if (manifest.size() < manifest_header_bytes || manifest.size() > mount.max_manifest_bytes)
    {
        throw std::invalid_argument("Invalid or oversized bundle manifest");
    }

    const auto size = static_cast<std::size_t>(manifest.size());
    asset_streamer storage{jobs,
                           {{"manifest", manifest}},
                           {.max_read_bytes = size, .max_resident_bytes = size},
                           {},
                           sinks};
    return parse_manifest(*read_metadata(storage, "manifest", size),
                          limits.max_bundle_temporary_bytes, mount);
}

/// @brief Capture every generation before reading any headers, then check every captured extent.
void load_members(jobs::job_system& jobs, bundle_index& index, const std::filesystem::path& root,
                  const diagnostics::services& sinks)
{
    auto& sources = index.package.sources;
    sources.reserve(index.members.size());
    for (std::size_t slot = 0; slot < index.members.size(); ++slot)
    {
        auto name = member_name(slot + 1);
        file_snapshot member{member_path(root, name)};
        if (member.size() != index.members[slot].size)
        {
            throw std::invalid_argument("Bundle member size mismatch: " + name);
        }

        sources.emplace(std::move(name), std::move(member));
    }

    // Distinct IDs in the checked headers also rule out aliases of a member.
    asset_streamer storage{jobs, sources, {.max_read_bytes = bundle_header_bytes}, {}, sinks};
    for (std::size_t slot = 0; slot < index.members.size(); ++slot)
    {
        validate_member(*read_metadata(storage, member_name(slot + 1), bundle_header_bytes), index,
                        slot);
    }

    for (const auto& entry : sources)
    {
        std::get<file_snapshot>(entry.second).validate();
    }
}
} // namespace

/// @brief Read metadata through the existing backend and publish only a complete candidate.
bundle_package load_bundle_package(jobs::job_system& jobs, const bundle_mount& mount,
                                   streamer_limits limits, const diagnostics::services& sinks)
{
    const diagnostics::operation_scope scope{sinks, {"catalog.mount_bundle", "streaming.setup"}};
    if (!mount.directory.is_absolute() || !mount.max_manifest_bytes ||
        mount.max_manifest_bytes > manifest_byte_limit || !limits.max_bundle_temporary_bytes)
    {
        throw std::invalid_argument("Invalid bundle mount directory or byte limits");
    }

    const auto root = std::filesystem::canonical(mount.directory);
    const file_snapshot manifest{member_path(root, mount.manifest)};
    auto index = load_manifest(jobs, manifest, mount, limits, sinks);
    load_members(jobs, index, root, sinks);
    manifest.validate();
    return std::move(index.package);
}
} // namespace atlas::streaming::detail
