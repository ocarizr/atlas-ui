/** @file @brief Resolve trusted source-root configuration at the storage boundary. */
#include <algorithm>
#include <atlas/diagnostics/services.hpp>
#include <atlas/streaming/catalog_streamer.hpp>
#include <map>
#include <set>
#include <stdexcept>

namespace atlas::streaming
{
namespace
{
/// @brief Validate and canonicalize configured roots independently of process working directory.
using root_map = std::map<std::string, std::filesystem::path, std::less<>>;

/// @brief Reject invalid roots before resolving any files.
std::optional<root_map> authorized_roots(std::span<const source_root> roots)
{
    root_map directories;
    if (roots.size() > 64)
    {
        return {};
    }

    for (const auto& root : roots)
    {
        if (root.key.empty() || root.key.size() > 64 || !root.directory.is_absolute())
        {
            return {};
        }

        std::error_code error;
        auto directory = std::filesystem::canonical(root.directory, error);
        if (error || !std::filesystem::is_directory(directory, error) || error ||
            !directories.emplace(root.key, std::move(directory)).second)
        {
            return {};
        }
    }

    return directories;
}

/// @brief Resolve one logical source under its authorized physical root before registration.
std::filesystem::path resolve_loose(const std::filesystem::path& root,
                                    const assets::asset_record& record)
{
    std::error_code error;
    auto path = std::filesystem::canonical(root / record.source.path, error);
    const auto [parent, child] = std::mismatch(root.begin(), root.end(), path.begin(), path.end());
    if (error || parent != root.end() || child == path.end() ||
        !std::filesystem::is_regular_file(path, error) || error)
    {
        return {};
    }

    return path;
}
} // namespace

/// @brief Build a complete private mount candidate before touching the native I/O worker.
std::optional<storage_mount> prepare_loose_mount(const assets::catalog& catalog,
                                                 std::span<const source_root> roots,
                                                 const diagnostics::services& sinks)
{
    diagnostics::operation_measurement scope{sinks, {"catalog.prepare_loose", "streaming.setup"}};
    const auto authorized = authorized_roots(roots);
    if (!authorized)
    {
        scope.fail();
        return std::nullopt;
    }

    const auto& directories = *authorized;
    std::set<std::filesystem::path> files;
    storage_mount result;
    const auto& records = catalog.document().records;
    result.sources.reserve(records.size());
    result.routes.reserve(records.size());
    for (const auto& record : records)
    {
        const auto root = directories.find(record.source.root);
        const auto key = assets::format_id(record.reference.id);
        if (root == directories.end())
        {
            scope.fail();
            return {};
        }

        auto path = resolve_loose(root->second, record);
        if (path.empty() || !files.insert(path).second)
        {
            scope.fail();
            return {};
        }

        file_snapshot snapshot{path};
        if (!snapshot.valid() || snapshot.size() != record.byte_size)
        {
            scope.fail();
            return {};
        }

        result.sources.emplace(key, std::move(snapshot));
        result.routes.push_back({record.reference, record.revision, key, 0});
    }

    return result;
}
} // namespace atlas::streaming
