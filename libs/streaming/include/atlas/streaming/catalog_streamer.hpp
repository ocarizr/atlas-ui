/**
 * @file
 * @brief Typed catalog mounts and generation-stamped reads over the existing streamer.
 */
#pragma once
#include <atlas/asset_crypto/bundle_cipher.hpp>
#include <atlas/assets/catalog.hpp>
#include <atlas/streaming/asset_streamer.hpp>
#include <span>

namespace atlas::streaming
{
/// @brief Trusted configuration binding for a catalog's logical source root.
struct source_root
{
    std::string key;                 ///< Case-sensitive catalog root key.
    std::filesystem::path directory; ///< Existing absolute directory authorized by the host.
};

/// @brief Explicit runtime selection of a read-only bundle package.
struct bundle_mount
{
    std::filesystem::path
        directory;                  ///< Existing absolute package directory authorized by the host.
    std::filesystem::path manifest; ///< Manifest path relative to the package directory.
    std::size_t max_manifest_bytes{std::size_t{8} * 1024 *
                                   1024}; ///< Maximum acquired manifest extent.
    asset_crypto::key_provider keys{};    ///< Explicit project-scoped credentials.
    bool require_encryption{};            ///< Reject replacement by a plain package.
    std::optional<assets::namespace_id> expected_space{}; ///< Trusted project identity, if pinned.
};

/// @brief Route a logical asset revision to a raw extent of a registered backing source.
struct asset_route
{
    assets::asset_ref reference; ///< Exact typed asset reference.
    std::uint64_t revision{};    ///< Must match the immutable catalog record.
    std::string backing;         ///< Logical key in this mount's low-level streamer registrations.
    std::uint64_t offset{};      ///< Backing-relative start of the catalog's logical extent.
};

/// @brief Candidate mount data built by loose-source or package bootstrap infrastructure.
struct storage_mount
{
    storage_mount() = default; ///< Start with no backing sources or routes.
    storage_mount(asset_catalog backing, std::vector<asset_route> entries); ///< Own prepared data.
    storage_mount(const storage_mount&) = default;            ///< Copy candidate metadata.
    storage_mount(storage_mount&&) noexcept(false) = default; ///< Transfer candidate metadata.
    storage_mount& operator=(const storage_mount&) = default; ///< Copy candidate metadata.
    storage_mount&
    operator=(storage_mount&&) noexcept(false) = default; ///< Transfer candidate data.

    asset_catalog sources;           ///< Authorized loose sources or pinned immutable memory.
    std::vector<asset_route> routes; ///< Exactly one route per catalog record.
};

/// @brief Validate canonical containment and logical lengths before registering loose files.
[[nodiscard]] std::optional<storage_mount>
prepare_loose_mount(const assets::catalog& catalog, std::span<const source_root> roots,
                    const diagnostics::services& sinks = {});

/// @brief Exact range relative to a typed asset, independent of physical backing and offset.
struct typed_read_request
{
    assets::asset_ref reference;       ///< Identity and expected type.
    std::uint64_t offset{};            ///< Asset-relative byte offset.
    std::size_t size{};                ///< Requested byte count.
    std::uint64_t expected_revision{}; ///< Zero accepts the mounted revision.
};

/// @brief Process-local publication token; never serialize it into authoring data.
struct read_stamp
{
    assets::asset_ref reference;      ///< Exact mounted asset.
    std::uint64_t revision{};         ///< Mounted authored content revision.
    std::uint64_t mount_generation{}; ///< Distinguishes replacement mounts even at equal revision.
};

/// @brief Logical metadata for one immutable mount, independent of its backing storage.
struct asset_metadata
{
    read_stamp stamp;          ///< Typed persistent identity, revision and mount generation.
    std::uint64_t byte_size{}; ///< Logical payload length in bytes.
};

/// @brief Read an entire typed asset within an explicit caller budget.
struct full_read_request
{
    assets::asset_ref reference;       ///< Identity and expected type.
    std::size_t max_bytes{};           ///< Inclusive byte ceiling; zero permits empty assets.
    std::uint64_t expected_revision{}; ///< Zero accepts the mounted revision.
};

/// @brief Ready callback owns its result and carries the generation to the publication owner.
using typed_read_completion = completion_callback<read_stamp, read_result>;

/// @brief Immutable validated mapping and existing asynchronous storage ownership for one mount.
class catalog_streamer
{
  public:
    /// @brief Validate the entire prepared mount before starting the storage worker.
    catalog_streamer(jobs::job_system& jobs, const assets::catalog& catalog, storage_mount storage,
                     streamer_limits limits = {}, buffer_provider buffers = {},
                     const diagnostics::services& sinks = {});
    /// @brief On the coordinator, acquire and validate a read-only package before publication.
    catalog_streamer(jobs::job_system& jobs, const bundle_mount& package,
                     streamer_limits limits = {}, buffer_provider buffers = {},
                     const diagnostics::services& sinks = {});
    ~catalog_streamer(); ///< Drain on the creating coordinator before releasing the job pool.
    catalog_streamer(const catalog_streamer&) = delete;            ///< One storage owner.
    catalog_streamer& operator=(const catalog_streamer&) = delete; ///< Replace mounts explicitly.

    /// @brief Whether the mount was validated and its coordinator started.
    [[nodiscard]] bool valid() const noexcept;

    /// @brief First failed mount validation, empty after a successful startup.
    [[nodiscard]] std::string_view mount_error() const noexcept
    {
        return error_;
    }

    /// @brief Look up immutable catalog metadata before scheduling reads.
    [[nodiscard]] assets::catalog_result<assets::asset_info>
    try_describe(assets::asset_ref reference) const;
    /// @brief Resolve typed metadata without exposing a path or a backing key.
    [[nodiscard]] assets::asset_info describe(assets::asset_ref reference) const;
    /// @brief Resolve metadata without submitting I/O or throwing on missing identities.
    [[nodiscard]] assets::catalog_result<asset_metadata>
    try_metadata(assets::asset_ref reference) const;
    /// @brief Resolve the mounted logical length and stamp without I/O or read admission.
    [[nodiscard]] asset_metadata metadata(assets::asset_ref reference) const;
    /// @brief Return whether the mounted payload uses the type's prepared representation.
    [[nodiscard]] bool is_prepared(assets::asset_ref reference) const;
    /// @brief Capture typed revision and mount identity without acquiring payload bytes.
    [[nodiscard]] read_stamp stamp(assets::asset_ref reference) const;
    /// @brief Validate identity, revision, range and budgets before callback publication.
    [[nodiscard]] read_admission try_read(typed_read_request request,
                                          typed_read_completion completion,
                                          read_options options = {});
    /// @brief Bound the whole logical extent before narrowing or reserving bytes.
    [[nodiscard]] read_admission try_read_full(full_read_request request,
                                               typed_read_completion completion,
                                               read_options options = {});
    /// @brief Validate logical range and revision before admitting the underlying read.
    read_ticket read(typed_read_request request, typed_read_completion completion,
                     read_options options = {});
    /// @brief Acquire the whole payload as one bounded, stamped read using the same quotas.
    read_ticket read_full(full_read_request request, typed_read_completion completion,
                          read_options options = {});
    /// @brief Check the stamp against the current mount on the resource publication owner.
    [[nodiscard]] bool accepts(read_stamp stamp) const noexcept;
    /// @brief Read admission, I/O and buffer accounting for this mount.
    [[nodiscard]] streamer_statistics statistics() const;
    /// @brief Stop admission and drain accepted callbacks on the coordinator.
    bool shutdown();

  private:
    /// @brief Submit one verified logical request to its raw or chunked backing route.
    read_admission admit(typed_read_request request, asset_metadata asset,
                         typed_read_completion completion, read_options options);
    struct impl;             ///< Validated immutable routes and native storage owner.
    std::string_view error_; ///< Static mount diagnostic retained even for a rejected candidate.
    std::unique_ptr<impl> impl_; ///< Private mount implementation.
};
} // namespace atlas::streaming
