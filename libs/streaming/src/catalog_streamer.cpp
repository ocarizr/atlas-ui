/** @file @brief Validate mount routes and forward stamped typed reads to the existing streamer. */
#include "bundle_routes.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>
#include <atlas/jobs/execution.hpp>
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
            return {};
        }
    } while (!next.compare_exchange_weak(value, value + 1, std::memory_order_relaxed));

    return value;
}

/// @brief Validate the registered backing once, before starting asynchronous acquisition.
std::optional<std::uint64_t> backing_extent(asset_source& source)
{
    if (const auto* memory = std::get_if<memory_asset>(&source))
    {
        if (!memory->bytes)
        {
            return {};
        }

        return memory->bytes->size();
    }

    if (const auto* loose = std::get_if<loose_file_asset>(&source))
    {
        std::error_code error;
        if (!loose->path.is_absolute() || !std::filesystem::is_regular_file(loose->path, error))
        {
            return {};
        }

        source = file_snapshot{loose->path};
    }

    const auto& snapshot = std::get<file_snapshot>(source);
    if (!snapshot.valid())
    {
        return {};
    }

    return snapshot.size();
}

/// @brief A complete prepared mount has one checked route per record and bounded backing metadata.
std::optional<std::map<assets::asset_id, asset_route>>
validate_routes(const assets::catalog& catalog, storage_mount& mount)
{
    if (!catalog.valid() || !jobs::is_coordinator_thread() ||
        mount.routes.size() != catalog.document().records.size() || mount.sources.size() > 4096)
    {
        return {};
    }

    std::map<assets::asset_id, asset_route> routes;
    std::map<std::string, std::uint64_t, std::less<>> extents;
    for (auto& route : mount.routes)
    {
        const auto resolved = catalog.try_resolve(route.reference);
        if (!resolved.has_value())
        {
            return {};
        }

        const auto& info = *resolved.value_if();
        const auto id = route.reference.id;
        const auto source = mount.sources.find(route.backing);
        if (info.revision != route.revision || source == mount.sources.end() ||
            route.backing.empty() || route.backing.size() > 128 ||
            route.backing.find('\0') != std::string::npos)
        {
            return {};
        }

        auto extent = extents.find(route.backing);
        if (extent == extents.end())
        {
            const auto size = backing_extent(source->second);
            if (!size)
            {
                return {};
            }

            extent = extents.emplace(route.backing, *size).first;
        }

        if (route.offset > extent->second || info.byte_size > extent->second - route.offset)
        {
            return {};
        }

        if (!routes.emplace(id, std::move(route)).second)
        {
            return {};
        }
    }

    if (extents.size() != mount.sources.size())
    {
        return {};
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
         std::map<assets::asset_id, asset_route> validated, streamer_limits limits,
         buffer_provider buffers, const diagnostics::services& sinks)
        : metadata{catalog}, routes{std::move(validated)}, generation{next_mount_generation()},
          reader{jobs, std::move(mount.sources), limits, std::move(buffers), sinks}
    {
    }

    /// @brief The bundle candidate has already validated the index and pinned member generations.
    impl(jobs::job_system& jobs, detail::bundle_package package, streamer_limits limits,
         buffer_provider buffers, const diagnostics::services& sinks)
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
                                   buffer_provider buffers, const diagnostics::services& sinks)
{
    diagnostics::operation_measurement scope{sinks, {"catalog.mount", "streaming.setup"}};
    auto routes = validate_routes(catalog, storage);
    if (!routes)
    {
        error_ = "Invalid asset routes or backing extent";
        scope.fail();
        return;
    }

    impl_ = std::make_unique<impl>(jobs, catalog, std::move(storage), std::move(*routes), limits,
                                   std::move(buffers), sinks);
    if (!valid())
    {
        scope.fail();
        error_ = "Cannot initialize storage coordinator";
        impl_.reset();
    }
}

/// @brief Publish the package catalog only after the storage boundary validates every member.
catalog_streamer::catalog_streamer(jobs::job_system& jobs, const bundle_mount& package,
                                   streamer_limits limits, buffer_provider buffers,
                                   const diagnostics::services& sinks)
{
    auto candidate = detail::load_bundle_package(error_, jobs, package, limits, sinks);
    if (!candidate)
    {
        if (error_.empty())
        {
            error_ = "Invalid bundle mount or member";
        }

        return;
    }

    impl_ = std::make_unique<impl>(jobs, std::move(*candidate), limits, std::move(buffers), sinks);
    if (!valid())
    {
        error_ = "Cannot initialize storage coordinator";
        impl_.reset();
    }
}

/// @brief The storage worker drains before the immutable route metadata is destroyed.
catalog_streamer::~catalog_streamer() = default;

/// @brief Return only metadata needed by the typed consumer.
assets::asset_info catalog_streamer::describe(assets::asset_ref reference) const
{
    const auto result = try_describe(reference);
    return result.has_value() ? *result.value_if() : assets::asset_info{};
}

/// @brief Preserve catalog diagnostics and attach the current mount identity on success.
bool catalog_streamer::valid() const noexcept
{
    return impl_ && impl_->generation && impl_->reader.valid();
}

/// @brief Return checked catalog metadata without initiating a read.
assets::catalog_result<assets::asset_info>
catalog_streamer::try_describe(assets::asset_ref reference) const
{
    if (!valid())
    {
        return assets::catalog_result<assets::asset_info>::failure(
            assets::catalog_error{assets::catalog_errc::invalid_metadata, "invalid storage mount"});
    }

    return impl_->metadata.try_resolve(reference);
}

/// @brief Resolve logical metadata and package layout only for mounted assets.
assets::catalog_result<asset_metadata>
catalog_streamer::try_metadata(assets::asset_ref reference) const
{
    auto found = try_describe(reference);
    if (auto* error = found.error_if())
    {
        return assets::catalog_result<asset_metadata>::failure(std::move(*error));
    }

    const auto& info = *found.value_if();
    return assets::catalog_result<asset_metadata>::success(
        asset_metadata{{info.reference, info.revision, impl_->generation}, info.byte_size});
}

/// @brief Stamp the logical extent from the same immutable catalog lookup.
asset_metadata catalog_streamer::metadata(assets::asset_ref reference) const
{
    const auto result = try_metadata(reference);
    return result.has_value() ? *result.value_if() : asset_metadata{};
}

/// @brief Check the exact reference before returning whether its logical bytes are prepared.
bool catalog_streamer::is_prepared(assets::asset_ref reference) const
{
    if (!try_describe(reference).has_value())
    {
        return false;
    }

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

namespace
{
/// @brief Translate catalog lookup failures into the admission vocabulary.
admission_errc lookup_failure(const assets::catalog_error& error) noexcept
{
    return error.code == assets::catalog_errc::type_mismatch ||
                   error.code == assets::catalog_errc::invalid_type
               ? admission_errc::type_mismatch
               : admission_errc::missing_asset;
}
} // namespace

/// @brief The mount snapshot remains immutable throughout validation and admission.
read_admission catalog_streamer::try_read(typed_read_request request,
                                          typed_read_completion completion, read_options options)
{
    const auto asset = try_metadata(request.reference);
    if (const auto* error = asset.error_if())
    {
        return read_admission::failure(lookup_failure(*error));
    }

    return admit(request, *asset.value_if(), std::move(completion), std::move(options));
}

/// @brief Check the caller limit before narrowing the logical byte count.
read_admission catalog_streamer::try_read_full(full_read_request request,
                                               typed_read_completion completion,
                                               read_options options)
{
    const auto resolved = try_metadata(request.reference);
    if (const auto* error = resolved.error_if())
    {
        return read_admission::failure(lookup_failure(*error));
    }

    const auto& asset = *resolved.value_if();
    if (asset.byte_size > request.max_bytes)
    {
        return read_admission::failure(admission_errc::read_limit);
    }

    return admit({request.reference, 0, static_cast<std::size_t>(asset.byte_size),
                  request.expected_revision},
                 asset, std::move(completion), std::move(options));
}

/// @brief Check the logical extent before translating to the raw backing offset.
read_ticket catalog_streamer::read(typed_read_request request, typed_read_completion completion,
                                   read_options options)
{
    return asset_streamer::ticket_for(try_read(request, std::move(completion), std::move(options)));
}

/// @brief Check the caller's ceiling before narrowing the logical length to a read size.
read_ticket catalog_streamer::read_full(full_read_request request, typed_read_completion completion,
                                        read_options options)
{
    return asset_streamer::ticket_for(
        try_read_full(request, std::move(completion), std::move(options)));
}

/// @brief Validate logical bounds before translating into physical backing coordinates.
read_admission catalog_streamer::admit(typed_read_request request, asset_metadata asset,
                                       typed_read_completion completion, read_options options)
{
    if (!completion)
    {
        return read_admission::failure(admission_errc::missing_completion);
    }

    if (request.expected_revision && request.expected_revision != asset.stamp.revision)
    {
        return read_admission::failure(admission_errc::stale_revision);
    }

    if (request.offset > asset.byte_size || request.size > asset.byte_size - request.offset)
    {
        return read_admission::failure(admission_errc::out_of_range);
    }

    read_completion deliver{asset.stamp, std::move(completion)};
    if (impl_->bundle)
    {
        auto key = assets::try_format_id(request.reference.id);
        if (!key.has_value())
        {
            return read_admission::failure(admission_errc::missing_asset);
        }

        return impl_->reader.submit({std::move(*key.value_if()), request.offset, request.size},
                                    std::move(deliver), std::move(options),
                                    locate_chunks(*impl_->bundle, request));
    }

    const auto found = impl_->routes.find(request.reference.id);
    if (found == impl_->routes.end())
    {
        return read_admission::failure(admission_errc::missing_asset);
    }

    const auto& route = found->second;
    return impl_->reader.try_read({route.backing, route.offset + request.offset, request.size},
                                  std::move(deliver), std::move(options));
}

/// @brief The current owner rejects completions from any retired mount or revision.
bool catalog_streamer::accepts(read_stamp stamp) const noexcept
{
    if (!valid() || impl_->closed.load() || stamp.mount_generation != impl_->generation)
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
    return valid() ? impl_->reader.statistics() : streamer_statistics{};
}

/// @brief Retire publication after the owner successfully drains the native reader.
bool catalog_streamer::shutdown()
{
    if (!valid() || !impl_->reader.shutdown())
    {
        return false;
    }

    impl_->closed.store(true);
    return true;
}
} // namespace atlas::streaming
