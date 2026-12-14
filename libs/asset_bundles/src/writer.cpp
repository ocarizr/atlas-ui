/** @file @brief Canonical bundle serialization and build-time verification. */
#include "plan.hpp"
#include "protection.hpp"
#include <algorithm>
#include <array>
#include <type_traits>

namespace atlas::asset_bundles
{
namespace
{
using namespace detail;
/// @brief Borrowed bytes for framing and integrity checks.
using bytes = std::span<const std::byte>;

/// @brief Continue FNV-1a over disjoint regions without including the manifest check.
std::uint64_t check(bytes data, std::uint64_t state = 14695981039346656037ULL)
{
    for (auto value : data)
    {
        state = (state ^ std::to_integer<unsigned>(value)) * 1099511628211ULL;
    }

    return state;
}

/// @brief Fixed-width little-endian wire fields, independent of host ABI.
struct table
{
    /// @brief Bytes accumulated in field order.
    buffer data;

    /// @brief Append the requested number of low bytes in little-endian order.

    template <unsigned width = 8> void number(std::uint64_t value)
    {
        for (unsigned i = 0; i < width; ++i)
        {
            data.push_back(static_cast<std::byte>(value & 255U));
            value >>= 8;
        }
    }

    /// @brief Append an already serialized extent.
    void append(bytes source)
    {
        data.insert(data.end(), source.begin(), source.end());
    }

    /// @brief Write a length-prefixed string.
    void text(std::string_view value)
    {
        number<4>(value.size());
        append(std::as_bytes(std::span(value)));
    }
};

/// @brief Padded Base64 with a fresh bit accumulator for each logical chunk.
buffer encode(bytes source)
{
    buffer result;
    result.reserve(encoded_size(source.size()));
    unsigned bits = 0;
    unsigned pending = 0;
    for (auto value : source)
    {
        bits = (bits << 8) | std::to_integer<unsigned>(value);
        pending += 8;
        while (pending >= 6)
        {
            pending -= 6;
            result.push_back(static_cast<std::byte>(base64_alphabet[(bits >> pending) & 63U]));
        }
    }

    if (pending != 0)
    {
        result.push_back(static_cast<std::byte>(base64_alphabet[(bits << (6 - pending)) & 63U]));
    }

    while (result.size() % 4 != 0)
    {
        result.push_back(std::byte{'='});
    }

    return result;
}

/// @brief Common framing shared by both file kinds.
table header(std::string_view magic, std::size_t length, bytes space, std::uint64_t identity,
             std::uint64_t last, std::uint64_t features)
{
    table output;
    output.append(std::as_bytes(std::span(magic)));
    output.number<2>(1);
    output.number<2>((features & 2) ? 2 : features);
    output.number(magic == "ATBM" ? 168 : header_size);
    output.number(length);
    output.number(features);
    output.append(space);
    output.number(identity);
    output.number(last);
    return output;
}

/// @brief Serialize metadata in ID order independently of physical placement.
struct index
{
    /// @brief Manifest tables in wire order.
    table members, assets, links, chunks;
    /// @brief Next link index.
    std::size_t link_count = 0;
    /// @brief Next chunk index.
    std::size_t chunk_count = 0;

    /// @brief Write catalog provenance and the canonical link span.
    void add_asset(const entry& item, const plan& layout)
    {
        const auto& record = item.record;
        auto owner = record.reference.id.local;
        assets.number(owner);
        assets.number(record.revision);
        assets.text(assets::format_type(record.reference.type));
        assets.text(record.importer);
        assets.number<4>(record.importer_version);
        assets.number<4>(record.settings_version);
        assets.number<4>(item.input.form == representation::original ? 1 : 2);
        assets.number<4>(item.schema);
        assets.number(item.input.bytes.size());
        assets.number<4>(link_count);
        assets.number<4>(record.dependencies.size() + record.products.size());
        assets.number<4>(chunk_count);
        assets.number<4>(item.chunks.size());
        auto link = [&](assets::asset_ref target, std::string_view role)
        {
            links.number(owner);
            links.number(target.id.local);
            links.number(layout.assets.at(target.id).record.revision);
            links.text(assets::format_type(target.type));
            links.text(role);
            ++link_count;
        };
        for (auto ref : record.dependencies)
        {
            link(ref, {});
        }

        for (const auto& product : record.products)
        {
            link(product.target, product.role);
        }
    }

    /// @brief Record both extents and the stored integrity check.
    void add_chunk(std::uint64_t owner, std::size_t ordinal, const chunk& part, bytes stored,
                   asset_crypto::suite suite)
    {
        chunks.number(owner);
        chunks.number(ordinal);
        chunks.number(part.logical);
        chunks.number(part.bytes.size());
        chunks.number(part.member_index + 1);
        chunks.number(part.offset);
        chunks.number(part.stored);
        chunks.number(check(stored));
        const auto codec = part.frame.empty() ? 0U : 1U;
        chunks.number<4>(codec);
        chunks.number<4>(codec); // Codec version.
        chunks.number<4>(1);     // Base64.
        chunks.number<4>(1);
        chunks.number<4>(static_cast<std::uint32_t>(suite));
        chunks.number<4>(part.key ? 1 : 0);
        chunks.number<4>(part.frame.size()); // Extent before Base64, zero for plain chunks.
        chunks.number<4>(part.key);          // Credential version for encrypted chunks.
        ++chunk_count;
    }

    /// @brief Frame the tables and compute the manifest check.
    buffer manifest(const plan& layout, bytes space, std::uint64_t identity,
                    const package_protection& protection, std::uint64_t features) const
    {
        const std::array tables{&members, &assets, &links, &chunks};
        const std::array counts{layout.lengths.size(), layout.assets.size(), link_count,
                                chunk_count};
        std::size_t size = 168;
        for (auto part : tables)
        {
            size += part->data.size();
        }

        const auto length = size + (protection.enabled() ? asset_crypto::trailer_bytes : 0);
        require(length <= std::size_t{8} * 1024 * 1024, "Bundle manifest size limit exceeded");
        auto output = header("ATBM", length, space, identity, 0x1000100000010ULL, features);
        std::size_t offset = 168;
        for (std::size_t i = 0; i < tables.size(); ++i)
        {
            output.number(counts[i]);
            output.number(offset);
            output.number(tables[i]->data.size());
            offset += tables[i]->data.size();
        }

        auto digest = check(output.data);
        for (auto part : tables)
        {
            digest = check(part->data, digest);
        }

        output.number(digest);
        for (auto part : tables)
        {
            output.append(part->data);
        }

        if (protection.enabled())
        {
            output.number<4>(static_cast<std::uint32_t>(layout.protection.algorithm));
            output.number<4>(layout.protection.default_key);
            output.append(protection.salt);
        }

        return std::move(output.data);
    }
};

/// @brief Compute the expected routes from trusted inputs. Only access preflighted extents.
template <class File>
buffer serialize(const plan& layout, std::span<File> files, package_protection& protection)
{
    index records;
    const auto features = (protection.enabled() ? 2U : 0U) | (layout.compressed ? 1U : 0U);
    auto space = std::as_bytes(std::span(layout.assets.begin()->first.space.bytes));
    for (const auto& [id, item] : layout.assets)
    {
        records.add_asset(item, layout);
        std::size_t ordinal = 0;
        for (const auto& part : item.chunks)
        {
            const auto source = part.frame.empty() ? part.bytes : bytes(part.frame);
            const auto counter = records.chunk_count + 1;
            auto& file = files[part.member_index];
            const auto stored = std::span(file.bytes).subspan(part.offset, part.stored);
            if constexpr (!std::is_const_v<File>)
            {
                const auto encoded = protection.enabled()
                                         ? encode(protection.seal(source, part.key, counter))
                                         : encode(source);
                require(encoded.size() == part.stored, "Wrong encoding length");
                std::ranges::copy(encoded, stored.begin());
            }
            else
            {
                const auto gap =
                    bytes(file.bytes).subspan(part.offset - part.padding, part.padding);
                require(std::ranges::all_of(gap,
                                            [](std::byte b)
                                            {
                                                return b == std::byte{};
                                            }),
                        "Nonzero bundle padding");
                if (protection.enabled())
                {
                    protection.verify(stored, source, part.key, counter);
                }
                else
                {
                    require(std::ranges::equal(stored, encode(source)), "Damaged stored payload");
                }
            }

            records.add_chunk(id.local, ordinal++, part, stored, layout.protection.algorithm);
        }
    }

    auto identity = check(records.chunks.data,
                          check(records.links.data, check(records.assets.data, check(space))));
    for (std::size_t i = 0; i < files.size(); ++i)
    {
        const auto name = "bundle_" + std::to_string(i + 1) + ".bin";
        auto length = layout.lengths[i];
        auto prefix = header("ATBB", length, space, identity, i + 1, features);
        records.members.number(i + 1);
        records.members.number(length);
        records.members.number(header_size);
        records.members.number(check(prefix.data));
        records.members.text(name);
        if constexpr (!std::is_const_v<File>)
        {
            files[i].name = name;
            std::ranges::copy(prefix.data, files[i].bytes.begin());
        }
        else
        {
            require(files[i].name == name &&
                        std::ranges::equal(bytes(files[i].bytes).first(header_size), prefix.data),
                    "Wrong bundle member");
        }
    }

    return records.manifest(layout, space, identity, protection, features);
}

/// @brief Compare all bytes, including alignment gaps, before transferring ownership.
void verify(const package& candidate, const plan& layout, package_protection& protection)
{
    require(candidate.members.size() == layout.lengths.size(), "Wrong member count");
    for (std::size_t i = 0; i < layout.lengths.size(); ++i)
    {
        require(candidate.members[i].bytes.size() == layout.lengths[i], "Wrong member extent");
    }

    const auto manifest = protection.authenticate(candidate.manifest);
    require(
        std::ranges::equal(serialize(layout, std::span(candidate.members), protection), manifest),
        "Wrong manifest");
}
} // namespace

/// @brief Run the same checks as the writer before publishing an intermediate generation.
void validate_inputs(const assets::catalog& snapshot, std::span<const assets::asset_ref> roots,
                     std::span<const payload> inputs, const options& profile)
{
    (void)plan(snapshot, roots, inputs, profile);
}

/// @brief Build and verify a candidate before transferring ownership.
package write(const assets::catalog& snapshot, std::span<const assets::asset_ref> roots,
              std::span<const payload> inputs, const options& profile)
{
    /// @brief Validate the input closure and preflight extents.
    const plan layout(snapshot, roots, inputs, profile);
    package result;
    for (auto length : layout.lengths)
    {
        result.members.push_back({{}, buffer(length)});
    }

    package_protection protection(layout.protection);
    result.manifest = serialize(layout, std::span(result.members), protection);
    protection.sign(result.manifest);
    verify(result, layout, protection);
    return result;
}

/// @brief Check the caller-owned candidate against the expected build.
void validate(const package& candidate, const assets::catalog& snapshot,
              std::span<const assets::asset_ref> roots, std::span<const payload> inputs,
              const options& profile)
{
    /// @brief Reconstruct expected routes and transforms from trusted build inputs.
    const plan layout(snapshot, roots, inputs, profile);
    package_protection protection(layout.protection, candidate.manifest);
    verify(candidate, layout, protection);
}
} // namespace atlas::asset_bundles
