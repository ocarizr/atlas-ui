/** @file @brief Parse bounded bundle tables and validate their logical and physical routes.
 */
#include "bundle_manifest.hpp"
#include <algorithm>
#include <array>
#include <limits>
#include <tuple>

namespace atlas::streaming::detail
{
/// @brief Continue the baseline integrity hash without materializing concatenated regions.
std::uint64_t bundle_check(std::span<const std::uint8_t> bytes, std::uint64_t state) noexcept
{
    for (auto byte : bytes)
    {
        state = (state ^ byte) * 1099511628211ULL;
    }

    return state;
}

/// @brief Member names are generated from the declared ID by the plain wire profile.
std::string member_name(std::uint64_t member)
{
    return "bundle_" + std::to_string(member) + ".bin";
}

/// @brief Transfer the checked route table and catalog into the private mount candidate.
bundle_package::bundle_package(assets::catalog metadata,
                               std::map<assets::asset_id, bundle_route> entries,
                               std::vector<bundle_chunk> parts)
    : catalog{std::move(metadata)}, routes{std::move(entries)}, chunks{std::move(parts)}
{
}

namespace
{
using byte_span = std::span<const std::uint8_t>;   ///< Borrow immutable acquired metadata.
constexpr std::size_t manifest_check_offset = 160; ///< Skip this u64 in the manifest check.
constexpr std::size_t chunk_record_bytes = 96;     ///< Fixed-width chunk descriptor.
constexpr std::size_t logical_chunk_limit =
    std::size_t{1024} * 1024; ///< Maximum writer chunk size.

/// @brief Reject malformed input before constructing a public catalog mount.
void require(bool condition, const char* message)
{
    if (!condition)
    {
        throw std::invalid_argument(message);
    }
}

/// @brief A cursor confined to one checked wire region.
struct cursor
{
    byte_span remaining; ///< Bytes not yet consumed.

    /// @brief Carve out an exact extent without overflowing or crossing the table boundary.
    byte_span take(std::size_t count)
    {
        require(count <= remaining.size(), "Truncated bundle metadata");
        const auto result = remaining.first(count);
        remaining = remaining.subspan(count);
        return result;
    }

    /// @brief Read a little-endian unsigned field of fixed wire width.
    std::uint64_t number(std::size_t width = 8)
    {
        std::uint64_t value = 0;
        std::size_t shift = 0;
        for (auto byte : take(width))
        {
            value |= static_cast<std::uint64_t>(byte) << shift;
            shift += 8;
        }

        return value;
    }

    /// @brief Read one unsigned 32-bit field without narrowing a wider wire value.
    std::uint32_t u32()
    {
        return static_cast<std::uint32_t>(number(4));
    }

    /// @brief Borrow a vocabulary token, bounding allocation and diagnostic copies.
    std::string_view text(std::size_t maximum)
    {
        const auto size = u32();
        require(size <= maximum, "Oversized bundle metadata token");
        const auto token = take(size);
        return {reinterpret_cast<const char*>(token.data()), token.size()};
    }
};

/// @brief Common package header fields used to verify routing against the declared profile.
struct header
{
    assets::namespace_id space; ///< Immutable project identity.
    std::uint64_t identity;     ///< Package ID binding the manifest and members.
    std::uint64_t final_word;   ///< Manifest profile or one-based member ID.
    std::uint64_t features;     ///< Required transform features.
};

/// @brief Check common framing before reading the profile-dependent tables.
header read_header(cursor& input, std::string_view magic, std::size_t header_size,
                   std::uint64_t file_size)
{
    const auto signature = input.take(magic.size());
    require(std::ranges::equal(signature, magic), "Invalid bundle signature");
    const auto major = input.number(2);
    const auto minor = input.number(2);
    require(major == 1 && minor <= 2, "Unsupported bundle format version");
    require(input.number() == header_size && input.number() == file_size, "Invalid bundle extent");
    const auto features = input.number();
    require(minor < 2 ? features == minor : (features == 2 || features == 3),
            "Unsupported bundle required features");
    header result{};
    result.features = features;
    std::ranges::copy(input.take(result.space.bytes.size()), result.space.bytes.begin());
    result.identity = input.number();
    result.final_word = input.number();
    return result;
}

/// @brief Authenticate the fixed footer before interpreting any table or opening members.
struct protection
{
    /// @brief Authenticated encryption suite selected by the footer.
    asset_crypto::suite suite{};
    /// @brief Public salt used for each credential in the package.
    asset_crypto::salt salt{};
    /// @brief Package-local ciphers cached during coordinator bootstrap.
    std::map<asset_crypto::key_id, std::shared_ptr<const asset_crypto::bundle_cipher>> keys;

    /// @brief Load an explicit credential once and retain only its derived key.
    std::shared_ptr<const asset_crypto::bundle_cipher> resolve(asset_crypto::key_id id,
                                                               const bundle_mount& mount)
    {
        require(id != 0, "Invalid bundle credential ID");
        if (const auto slot = keys.find(id); slot != keys.end())
        {
            return slot->second;
        }

        const auto key = mount.keys(id);
        require(bool(key), "Missing bundle encryption credential");
        auto derived = asset_crypto::bundle_cipher::create(suite, *key, salt, id);
        require(derived.has_value(), "Bundle cryptography or authentication failure");
        return keys.emplace(id, std::move(*derived.value_if())).first->second;
    }
};

/// @brief Check host policy and authenticate the complete manifest prefix.
protection authenticate(byte_span& bytes, const header& common, const bundle_mount& mount)
{
    protection result;
    const bool encrypted = (common.features & 2) != 0;
    require(!mount.expected_space || common.space == *mount.expected_space,
            "Bundle project identity mismatch");
    require(encrypted || !mount.require_encryption, "Bundle encryption is required");
    if (!encrypted)
    {
        return {};
    }

    require(bool(mount.keys), "Missing bundle encryption credential provider");
    require(bytes.size() >= manifest_header_bytes + asset_crypto::trailer_bytes,
            "Truncated encrypted bundle manifest");
    cursor footer{bytes.last(asset_crypto::trailer_bytes)};
    result.suite = static_cast<asset_crypto::suite>(footer.u32());
    require(asset_crypto::supported(result.suite), "Unsupported bundle encryption suite");
    const auto key = footer.u32();
    std::ranges::copy(std::as_bytes(footer.take(result.salt.size())), result.salt.begin());
    asset_crypto::tag proof{};
    std::ranges::copy(std::as_bytes(footer.take(proof.size())), proof.begin());
    const auto verified =
        result.resolve(key, mount)
            ->open(0, std::as_bytes(bytes.first(bytes.size() - proof.size())), {}, proof);
    require(verified.has_value(), "Bundle cryptography or authentication failure");
    bytes = bytes.first(bytes.size() - asset_crypto::trailer_bytes);
    return {result.suite, result.salt, std::move(result.keys)};
}

/// @brief Bounded record count and exact table region.
struct table
{
    std::size_t count; ///< Number of records.
    cursor data;       ///< Independent table cursor.
};

/// @brief Validate directory order, bounded counts and minimum encoded sizes before allocating.
table read_table(cursor& directory, byte_span bytes, std::size_t& start, std::size_t limit,
                 std::size_t minimum)
{
    const auto count = directory.number();
    const auto offset = directory.number();
    const auto length = directory.number();
    require(count <= limit && offset == start && length <= bytes.size() - start &&
                count <= length / minimum,
            "Invalid bundle table extent or count");
    const auto size = static_cast<std::size_t>(length);
    const auto data = bytes.subspan(start, size);
    start += size;
    return {static_cast<std::size_t>(count), {data}};
}

/// @brief Read one of the supported original or prepared payload schema declarations.
std::uint32_t read_schema(cursor& data, assets::asset_type type)
{
    const auto form = data.u32();
    const auto schema = data.u32();
    if (form == 1 && schema == 1)
    {
        return 0;
    }

    const auto supported =
        assets::is_ui(type)                ? schema >= 2 && schema <= 15
        : type == assets::asset_type::flow ? schema >= 1 && schema <= 2
        : type == assets::asset_type::view_model || type == assets::asset_type::palette
            ? schema == 1
            : false;
    require(form == 2 && supported, "Unsupported bundle payload representation or schema");
    return schema;
}

/// @brief Read an asset record and its canonical link and chunk counts.
struct asset_entry
{
    bundle_route route;     ///< Contiguous logical chunk span.
    std::size_t link_count; ///< Adjacent required and derived links.
};

/// @brief Read sequential asset records without importing authoring source paths.
auto read_assets(table& entries, const table& links, const table& chunks,
                 assets::catalog_document& draft)
{
    std::vector<asset_entry> index;
    index.reserve(entries.count);
    draft.records.reserve(entries.count);
    std::uint64_t previous = 0;
    std::size_t link_index = 0;
    std::size_t chunk_index = 0;
    for (std::size_t slot = 0; slot < entries.count; ++slot)
    {
        auto& data = entries.data;
        assets::asset_record record{};
        const auto id = data.number();
        require(previous < id && id < std::numeric_limits<std::uint64_t>::max(),
                "Duplicate or invalid bundle asset ID");
        previous = id;
        record.revision = data.number();
        record.reference = {{draft.space, id}, assets::parse_type(data.text(32))};
        record.importer = data.text(64);
        record.importer_version = data.u32();
        record.settings_version = data.u32();
        const auto schema = read_schema(data, record.reference.type);
        record.byte_size = data.number();
        const auto first_link = data.u32();
        const auto link_count = data.u32();
        const auto first_chunk = data.u32();
        const auto chunk_count = data.u32();
        require(first_link == link_index && link_count <= links.count - link_index &&
                    link_count <= 64 && first_chunk == chunk_index &&
                    chunk_count <= chunks.count - chunk_index,
                "Invalid bundle asset link or chunk span");
        link_index += link_count;
        chunk_index += chunk_count;
        // Internal catalog graph validation needs unique locators. They are never used for I/O.
        record.source = {"bundle", std::to_string(id)};
        draft.records.push_back(std::move(record));
        index.push_back({{first_chunk, chunk_count, schema}, link_count});
    }

    require(entries.data.remaining.empty() && link_index == links.count &&
                chunk_index == chunks.count,
            "Unaccounted bundle asset, link or chunk records");
    draft.next_local = previous + 1;
    return index;
}

/// @brief Validate exact target types and revisions and keep required links before sorted roles.
void read_links(table& links, assets::catalog_document& draft, std::span<const asset_entry> index)
{
    auto& data = links.data;
    for (std::size_t slot = 0; slot < index.size(); ++slot)
    {
        auto& owner = draft.records[slot];
        std::uint64_t previous_target = 0;
        std::string_view previous_role;
        for (std::size_t link = 0; link < index[slot].link_count; ++link)
        {
            require(data.number() == owner.reference.id.local, "Invalid bundle link owner");
            const auto local = data.number();
            const auto revision = data.number();
            const assets::asset_ref target{{draft.space, local}, assets::parse_type(data.text(32))};
            const auto role = data.text(64);
            const auto found = std::ranges::lower_bound(draft.records, local, {},
                                                        [](const auto& record)
                                                        {
                                                            return record.reference.id.local;
                                                        });
            require(found != draft.records.end() && found->reference == target &&
                        found->revision == revision,
                    "Missing or stale typed bundle link target");
            if (role.empty())
            {
                require(previous_role.empty() && local > previous_target,
                        "Invalid bundle dependency order");
                owner.dependencies.push_back(target);
                previous_target = local;
            }
            else
            {
                require(role > previous_role, "Invalid bundle product role order");
                owner.products.push_back({std::string{role}, target});
                previous_role = role;
            }
        }
    }

    require(data.remaining.empty(), "Trailing bundle link bytes");
}

/// @brief Read transform descriptors and prove an exact partition for each logical asset.
auto read_chunks(table& chunks, const assets::catalog_document& draft,
                 std::span<const asset_entry> index, bool compressed, protection& encryption,
                 const bundle_mount& mount)
{
    auto& data = chunks.data;
    std::vector<bundle_chunk> result;
    result.reserve(chunks.count);
    bool has_frame = false;
    for (std::size_t slot = 0; slot < index.size(); ++slot)
    {
        const auto& owner = draft.records[slot];
        std::uint64_t logical = 0;
        for (std::size_t part = 0; part < index[slot].route.chunk_count; ++part)
        {
            require(data.number() == owner.reference.id.local && data.number() == part &&
                        data.number() == logical,
                    "Invalid bundle chunk owner, ordinal or logical offset");
            const auto size = data.number();
            const auto member = data.number();
            const auto offset = data.number();
            const auto stored = data.number();
            const auto check = data.number();
            const auto codec = data.u32();
            const auto version = data.u32();
            require(((codec == 0 && version == 0) || (compressed && codec == 1 && version == 1)) &&
                        data.u32() == 1 && data.u32() == 1,
                    "Unsupported bundle chunk transform");
            const auto suite = data.u32();
            const auto version_encryption = data.u32();
            const auto frame = data.u32();
            const auto key = data.u32();
            const bool encrypted = encryption.suite != asset_crypto::suite::none;
            require(suite == static_cast<std::uint32_t>(encryption.suite) &&
                        (encrypted ? version_encryption == 1 && key != 0
                                   : version_encryption == 0 && key == 0),
                    "Unsupported bundle chunk encryption");
            const auto intermediate =
                (codec == 0 ? size : frame) + (encrypted ? asset_crypto::tag_bytes : 0);
            require(size > 0 && size <= logical_chunk_limit && size <= owner.byte_size - logical &&
                        (codec == 0 ? frame == 0 : frame >= 9 && frame < size) &&
                        stored == ((intermediate + 2) / 3) * 4,
                    "Invalid bundle chunk lengths");
            result.push_back({logical, static_cast<std::size_t>(size), member, offset,
                              static_cast<std::size_t>(stored), check, 0, frame,
                              encrypted ? encryption.resolve(key, mount) : nullptr,
                              result.size() + 1});
            has_frame |= frame != 0;
            logical += size;
        }

        require(logical == owner.byte_size, "Incomplete logical bundle extent");
    }

    require(data.remaining.empty() && has_frame == compressed,
            "Inconsistent bundle compression feature or chunk extent");
    return result;
}

/// @brief Prove every member has exactly the expected non-aliased aligned physical ranges.
void validate_placement(std::vector<bundle_chunk>& chunks, std::span<const bundle_member> members,
                        std::size_t temporary_limit)
{
    std::vector<bundle_chunk*> physical;
    physical.reserve(chunks.size());
    for (auto& chunk : chunks)
    {
        physical.push_back(&chunk);
    }

    std::ranges::sort(physical, {},
                      [](const bundle_chunk* chunk)
                      {
                          return std::tie(chunk->member, chunk->stored_offset);
                      });
    auto next = physical.begin();
    for (std::size_t slot = 0; slot < members.size(); ++slot)
    {
        const auto extent = members[slot].size;
        std::uint64_t end = bundle_header_bytes;
        for (; next != physical.end() && (*next)->member == slot + 1; ++next)
        {
            auto& chunk = **next;
            const auto gap = (16 - end % 16) % 16;
            require(gap <= extent - end && chunk.stored_offset == end + gap &&
                        chunk.stored_size <= extent - chunk.stored_offset,
                    "Invalid or overflowing physical bundle extent");
            chunk.padding = static_cast<std::size_t>(gap);
            require(chunk.temporary_size() <= temporary_limit,
                    "Bundle chunk exceeds temporary byte limit");
            end = chunk.stored_offset + chunk.stored_size;
        }

        require(end == extent, "Unaccounted physical bundle extent");
    }

    require(next == physical.end(), "Missing member for bundle chunk");
}

/// @brief Require unique canonical member names and exact fixed header sizes.
auto read_members(table& members)
{
    std::vector<bundle_member> result;
    result.reserve(members.count);
    for (std::size_t index = 0; index < members.count; ++index)
    {
        auto& data = members.data;
        const auto id = data.number();
        const auto size = data.number();
        const auto header_size = data.number();
        const auto check = data.number();
        require(id == index + 1 && size >= bundle_header_bytes &&
                    header_size == bundle_header_bytes && data.text(32) == member_name(id),
                "Invalid bundle member metadata");
        result.push_back({size, check});
    }

    require(!result.empty() && members.data.remaining.empty(),
            "Missing or trailing bundle member metadata");
    return result;
}
} // namespace

/// @brief Validate private metadata before the storage owner checks the actual member generations.
bundle_index parse_manifest(std::span<const std::uint8_t> bytes, std::size_t temporary_limit,
                            const bundle_mount& mount)
{
    cursor input{bytes};
    const auto header = read_header(input, "ATBM", manifest_header_bytes, bytes.size());
    require(header.final_word == 0x1000100000010ULL, "Unsupported bundle manifest profile");
    auto encryption = authenticate(bytes, header, mount);
    std::size_t start = manifest_header_bytes;
    require(bytes.size() >= start, "Truncated bundle manifest header");
    auto members = read_table(input, bytes, start, 4096, 48);
    const auto asset_start = start;
    auto assets = read_table(input, bytes, start, 4096, 64);
    auto links = read_table(input, bytes, start, 16384, 32);
    auto chunks = read_table(input, bytes, start, 65536, chunk_record_bytes);
    const auto expected = input.number();
    require(start == bytes.size() &&
                expected == bundle_check(bytes.subspan(manifest_header_bytes),
                                         bundle_check(bytes.first(manifest_check_offset))),
            "Bundle manifest integrity failure");
    require(header.identity ==
                bundle_check(bytes.subspan(asset_start), bundle_check(header.space.bytes)),
            "Bundle package identity mismatch");

    auto member_list = read_members(members);
    assets::catalog_document draft{header.space};
    const auto entries = read_assets(assets, links, chunks, draft);
    read_links(links, draft, entries);
    auto parts = read_chunks(chunks, draft, entries, (header.features & 1) != 0, encryption, mount);
    validate_placement(parts, member_list, temporary_limit);
    std::map<assets::asset_id, bundle_route> routes;
    for (std::size_t slot = 0; slot < entries.size(); ++slot)
    {
        routes.emplace(draft.records[slot].reference.id, entries[slot].route);
    }

    return {{assets::catalog::compile(std::move(draft)), std::move(routes), std::move(parts)},
            header.identity,
            std::move(member_list),
            header.features};
}

/// @brief Validate every actual member against its pinned extent and package identity.
void validate_member(std::span<const std::uint8_t> bytes, const bundle_index& index,
                     std::size_t slot)
{
    const auto& member = index.members.at(slot);
    require(bytes.size() == bundle_header_bytes && bundle_check(bytes) == member.check,
            "Bundle member header integrity failure");
    cursor input{bytes};
    const auto header = read_header(input, "ATBB", bundle_header_bytes, member.size);
    require(header.space == index.package.catalog.document().space &&
                header.identity == index.identity && header.final_word == slot + 1 &&
                header.features == index.features,
            "Bundle member does not belong to the mounted package");
}
} // namespace atlas::streaming::detail
