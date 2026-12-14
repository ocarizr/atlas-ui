/** @file @brief Validate mount routes and forward stamped typed reads to the existing streamer. */
#include "bundle_routes.hpp"
#include <algorithm>
#include <atomic>
#include <limits>
#include <map>
#include <stdexcept>

namespace atlas::streaming
{
/// @brief Take ownership of the caller's prepared storage data.
storage_mount::storage_mount(asset_catalog backing, std::vector<asset_route> entries)
    : sources{std::move(backing)}, routes{std::move(entries)}
{
}

namespace
{
/// @brief Never reuse a runtime mount identity, even when content metadata is unchanged.
std::uint64_t next_mount_generation()
{
    static std::atomic<std::uint64_t> next{1};
    auto value = next.load(std::memory_order_relaxed);
    do
    {
        if (value == std::numeric_limits<std::uint64_t>::max())
        {
            throw std::overflow_error("Asset mount generation exhausted");
        }
    } while (!next.compare_exchange_weak(value, value + 1, std::memory_order_relaxed));

    return value;
}

/// @brief Validate the registered backing once, before starting asynchronous acquisition.
std::uint64_t backing_extent(asset_source& source, std::string_view key)
{
    if (const auto* memory = std::get_if<memory_asset>(&source))
    {
        if (!memory->bytes)
        {
            throw std::invalid_argument("Null memory backing for " + std::string{key});
        }

        return memory->bytes->size();
    }

    if (const auto* loose = std::get_if<loose_file_asset>(&source))
    {
        std::error_code error;
        if (!loose->path.is_absolute() || !std::filesystem::is_regular_file(loose->path, error))
        {
            throw std::invalid_argument("Missing or unauthorized file backing for " +
                                        std::string{key});
        }

        source = file_snapshot{loose->path};
    }

    return std::get<file_snapshot>(source).size();
}

/// @brief A complete prepared mount has one checked route per record and bounded backing metadata.
auto validate_routes(const assets::catalog& catalog, storage_mount& mount)
{
    if (mount.routes.size() != catalog.document().records.size() || mount.sources.size() > 4096)
    {
        throw std::invalid_argument("Incomplete or oversized asset mount");
    }

    std::map<assets::asset_id, asset_route> routes;
    std::map<std::string, std::uint64_t, std::less<>> extents;
    for (auto& route : mount.routes)
    {
        const auto info = catalog.resolve(route.reference);
        const auto id = route.reference.id;
        const auto source = mount.sources.find(route.backing);
        if (info.revision != route.revision || source == mount.sources.end() ||
            route.backing.empty() || route.backing.size() > 128 ||
            route.backing.find('\0') != std::string::npos)
        {
            throw std::invalid_argument("Stale or missing asset route: " + assets::format_id(id));
        }

        auto extent = extents.find(route.backing);
        if (extent == extents.end())
        {
            extent =
                extents.emplace(route.backing, backing_extent(source->second, route.backing)).first;
        }

        if (route.offset > extent->second || info.byte_size > extent->second - route.offset)
        {
            throw std::out_of_range("Asset route exceeds backing extent: " + assets::format_id(id));
        }

        if (!routes.emplace(id, std::move(route)).second)
        {
            throw std::invalid_argument("Duplicate asset route: " + assets::format_id(id));
        }
    }

    if (extents.size() != mount.sources.size())
    {
        throw std::invalid_argument("Unused backing source in asset mount");
    }

    return routes;
}

/// @brief Select precisely the intersecting chunks without allocating per-read route metadata.
std::span<const detail::bundle_chunk> locate_chunks(const detail::bundle_package& package,
                                                    const typed_read_request& request)
{
    if (!request.size)
    {
        return {};
    }

    const auto& route = package.routes.at(request.reference.id);
    const auto chunks = std::span{package.chunks}.subspan(route.first_chunk, route.chunk_count);
    const auto first =
        std::ranges::upper_bound(chunks, request.offset, {},
                                 [](const auto& chunk)
                                 {
                                     return chunk.logical_offset + chunk.logical_size;
                                 });
    const auto last = std::ranges::lower_bound(first, chunks.end(), request.offset + request.size,
                                               {}, &detail::bundle_chunk::logical_offset);
    return {first, last};
}
} // namespace

/// @brief Immutable route data is fully checked before the storage owner is constructed.
struct catalog_streamer::impl
{
    /// @brief Construct the reader only after validating every mounted logical range.
    impl(jobs::job_system& jobs, const assets::catalog& catalog, storage_mount&& mount,
         streamer_limits limits, std::shared_ptr<std::pmr::memory_resource> buffers,
         const diagnostics::services& sinks)
        : metadata{catalog}, routes{validate_routes(catalog, mount)},
          generation{next_mount_generation()},
          reader{jobs, std::move(mount.sources), limits, std::move(buffers), sinks}
    {
    }

    /// @brief The bundle candidate has already validated the index and pinned member generations.
    impl(jobs::job_system& jobs, detail::bundle_package package, streamer_limits limits,
         std::shared_ptr<std::pmr::memory_resource> buffers, const diagnostics::services& sinks)
        : metadata{package.catalog}, bundle{std::move(package)},
          generation{next_mount_generation()},
          reader{jobs, std::move(bundle->sources), limits, std::move(buffers), sinks}
    {
    }

    const assets::catalog metadata; ///< Immutable typed metadata kept through the mount.
    const std::map<assets::asset_id, asset_route> routes; ///< Validated raw backing extents.
    std::optional<detail::bundle_package> bundle; ///< Immutable package routes for chunked reads.
    const std::uint64_t generation;               ///< Unique process-local publication identity.
    std::atomic_bool closed{};                    ///< Shutdown retires the publication identity.
    asset_streamer reader; ///< Existing bounded memory/IOCP backend and coordinator lifecycle.
};

/// @brief Initialize one mount without changing the string-keyed streamer API.
catalog_streamer::catalog_streamer(jobs::job_system& jobs, const assets::catalog& catalog,
                                   storage_mount storage, streamer_limits limits,
                                   std::shared_ptr<std::pmr::memory_resource> buffers,
                                   const diagnostics::services& sinks)
{
    const diagnostics::operation_scope scope{sinks, {"catalog.mount", "streaming.setup"}};
    impl_ = std::make_unique<impl>(jobs, catalog, std::move(storage), limits, std::move(buffers),
                                   sinks);
}

/// @brief Publish the package catalog only after the storage boundary validates every member.
catalog_streamer::catalog_streamer(jobs::job_system& jobs, const bundle_mount& package,
                                   streamer_limits limits,
                                   std::shared_ptr<std::pmr::memory_resource> buffers,
                                   const diagnostics::services& sinks)
    : impl_{std::make_unique<impl>(jobs, detail::load_bundle_package(jobs, package, limits, sinks),
                                   limits, std::move(buffers), sinks)}
{
}

/// @brief The storage worker drains before the immutable route metadata is destroyed.
catalog_streamer::~catalog_streamer() = default;

/// @brief Return only metadata needed by the typed consumer.
assets::asset_info catalog_streamer::describe(assets::asset_ref reference) const
{
    return impl_->metadata.resolve(reference);
}

/// @brief Stamp the logical extent from the same immutable catalog lookup.
asset_metadata catalog_streamer::metadata(assets::asset_ref reference) const
{
    const auto info = describe(reference);
    return {{info.reference, info.revision, impl_->generation}, info.byte_size};
}

/// @brief Check the exact reference before returning whether its logical bytes are prepared.
bool catalog_streamer::is_prepared(assets::asset_ref reference) const
{
    (void)describe(reference);
    if (const auto& bundle = impl_->bundle)
    {
        return bundle->routes.at(reference.id).prepared_schema != 0;
    }

    return false;
}

/// @brief Use the same publication identity for metadata-only dependencies and reads.
read_stamp catalog_streamer::stamp(assets::asset_ref reference) const
{
    return metadata(reference).stamp;
}

/// @brief Check the logical extent before translating to the raw backing offset.
std::future<void> catalog_streamer::read(typed_read_request request,
                                         typed_read_completion completion, read_options options)
{
    return read_resolved(request, metadata(request.reference), std::move(completion),
                         std::move(options));
}

/// @brief Check the caller's ceiling before narrowing the logical length to a read size.
std::future<void> catalog_streamer::read_full(full_read_request request,
                                              typed_read_completion completion,
                                              read_options options)
{
    const auto asset = metadata(request.reference);
    if (asset.byte_size > request.max_bytes)
    {
        throw std::length_error("Full read exceeds the caller byte limit: " +
                                assets::format_id(request.reference.id));
    }

    return read_resolved({request.reference, 0, static_cast<std::size_t>(asset.byte_size),
                          request.expected_revision},
                         asset, std::move(completion), std::move(options));
}

/// @brief Share validation and delivery across exact-range and full-asset requests.
std::future<void> catalog_streamer::read_resolved(typed_read_request request, asset_metadata asset,
                                                  typed_read_completion completion,
                                                  read_options options)
{
    if (!completion ||
        (request.expected_revision && request.expected_revision != asset.stamp.revision))
    {
        throw std::invalid_argument("Missing typed read callback or stale revision: " +
                                    assets::format_id(request.reference.id));
    }

    if (request.offset > asset.byte_size || request.size > asset.byte_size - request.offset)
    {
        throw std::out_of_range("Typed read exceeds logical asset extent: " +
                                assets::format_id(request.reference.id));
    }

    auto deliver = [stamp = asset.stamp, complete = std::move(completion)](read_result result)
    {
        complete(stamp, std::move(result));
    };
    if (impl_->bundle)
    {
        return impl_->reader.read_bundle(
            {assets::format_id(request.reference.id), request.offset, request.size},
            locate_chunks(*impl_->bundle, request), std::move(deliver), std::move(options));
    }

    const auto& route = impl_->routes.at(request.reference.id);
    return impl_->reader.read({route.backing, route.offset + request.offset, request.size},
                              std::move(deliver), std::move(options));
}

/// @brief The current owner rejects completions from any retired mount or revision.
bool catalog_streamer::accepts(read_stamp stamp) const noexcept
{
    if (impl_->closed.load() || stamp.mount_generation != impl_->generation)
    {
        return false;
    }

    const auto& records = impl_->metadata.document().records;
    const auto record = std::ranges::lower_bound(records, stamp.reference.id, {},
                                                 [](const auto& entry)
                                                 {
                                                     return entry.reference.id;
                                                 });
    return record != records.end() && record->reference == stamp.reference &&
           record->revision == stamp.revision;
}

/// @brief Read the underlying stream and buffer high-water counters.
streamer_statistics catalog_streamer::statistics() const
{
    return impl_->reader.statistics();
}

/// @brief Retire publication after the owner successfully drains the native reader.
void catalog_streamer::shutdown()
{
    impl_->reader.shutdown();
    impl_->closed.store(true);
}
} // namespace atlas::streaming
