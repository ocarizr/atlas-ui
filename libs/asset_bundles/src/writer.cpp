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
    bundle_result<buffer> manifest(const plan& layout, bytes space, std::uint64_t identity,
                                   const package_protection& protection,
                                   std::uint64_t features) const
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
        if (!(length <= std::size_t{8} * 1024 * 1024))
        {
            return bundle_result<buffer>::failure(
                bundle_error{bundle_errc::placement, "Bundle manifest size limit exceeded"});
        }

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

        return bundle_result<buffer>::success(std::move(output.data));
    }
};

/// @brief Encode the exact planned bytes only after optional authenticated sealing succeeds.
bundle_result<buffer> encode_chunk(bytes source, package_protection& protection,
                                   chunk_identity identity)
{
    if (!protection.enabled())
    {
        return bundle_result<buffer>::success(encode(source));
    }

    auto sealed = protection.seal(source, identity);
    if (const auto* error = sealed.error_if())
    {
        return bundle_result<buffer>::failure(*error);
    }

    return bundle_result<buffer>::success(encode(*sealed.value_if()));
}

/// @brief Compute the expected routes from trusted inputs. Only access preflighted extents.
template <class File>
bundle_result<buffer> serialize(const plan& layout, std::span<File> files,
                                package_protection& protection)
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
            const chunk_identity identity{.key = part.key, .counter = records.chunk_count + 1};
            auto& file = files[part.member_index];
            const auto stored = std::span(file.bytes).subspan(part.offset, part.stored);
            if constexpr (!std::is_const_v<File>)
            {
                auto encoded_chunk = encode_chunk(source, protection, identity);
                if (const auto* error = encoded_chunk.error_if())
                {
                    return bundle_result<buffer>::failure(*error);
                }

                const auto& encoded = *encoded_chunk.value_if();
                if (!(encoded.size() == part.stored))
                {
                    return bundle_result<buffer>::failure(
                        bundle_error{bundle_errc::verification, "Wrong encoding length"});
                }

                std::ranges::copy(encoded, stored.begin());
            }
            else
            {
                const auto gap =
                    bytes(file.bytes).subspan(part.offset - part.padding, part.padding);
                if (!(std::ranges::all_of(gap,
                                          [](std::byte b)
                                          {
                                              return b == std::byte{};
                                          })))
                {
                    return bundle_result<buffer>::failure(
                        bundle_error{bundle_errc::verification, "Nonzero bundle padding"});
                }

                if (protection.enabled())
                {
                    const auto verified = protection.verify(stored, source, identity);
                    if (const auto* error = verified.error_if())
                    {
                        return bundle_result<buffer>::failure(*error);
                    }
                }
                else
                {
                    if (!(std::ranges::equal(stored, encode(source))))
                    {
                        return bundle_result<buffer>::failure(
                            bundle_error{bundle_errc::verification, "Damaged stored payload"});
                    }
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
            if (!(files[i].name == name &&
                  std::ranges::equal(bytes(files[i].bytes).first(header_size), prefix.data)))
            {
                return bundle_result<buffer>::failure(
                    bundle_error{bundle_errc::verification, "Wrong bundle member"});
            }
        }
    }

    return records.manifest(layout, space, identity, protection, features);
}

/// @brief Compare all bytes, including alignment gaps, before transferring ownership.
bundle_status verify(const package& candidate, const plan& layout, package_protection& protection)
{
    if (!(candidate.members.size() == layout.lengths.size()))
    {
        return bundle_status::failure(
            bundle_error{bundle_errc::verification, "Wrong member count"});
    }

    for (std::size_t i = 0; i < layout.lengths.size(); ++i)
    {
        if (!(candidate.members[i].bytes.size() == layout.lengths[i]))
        {
            return bundle_status::failure(
                bundle_error{bundle_errc::verification, "Wrong member extent"});
        }
    }

    auto authenticated = protection.authenticate(candidate.manifest);
    if (!authenticated.has_value())
    {
        return authenticated;
    }

    auto manifest = std::span(candidate.manifest);
    if (protection.enabled())
    {
        manifest = manifest.first(manifest.size() - asset_crypto::tag_bytes);
    }

    const auto expected = serialize(layout, std::span(candidate.members), protection);
    if (const auto* error = expected.error_if())
    {
        return bundle_status::failure(*error);
    }

    if (!(std::ranges::equal(*expected.value_if(), manifest)))
    {
        return bundle_status::failure(bundle_error{bundle_errc::verification, "Wrong manifest"});
    }

    return bundle_status::success();
}
} // namespace

/// @brief Run the same checks as the writer before publishing an intermediate generation.
bundle_status validate_inputs(const assets::catalog& snapshot,
                              std::span<const assets::asset_ref> roots,
                              std::span<const payload> inputs, const options& profile)
{
    return plan{profile}.prepare(snapshot, roots, inputs, profile);
}

/// @brief Build and verify a candidate before transferring ownership.
bundle_result<package> write(const assets::catalog& snapshot,
                             std::span<const assets::asset_ref> roots,
                             std::span<const payload> inputs, const options& profile)
{
    /// @brief Validate the input closure and preflight extents.
    plan layout{profile};
    auto ready = layout.prepare(snapshot, roots, inputs, profile);
    if (const auto* error = ready.error_if())
    {
        return bundle_result<package>::failure(*error);
    }

    package result;
    for (auto length : layout.lengths)
    {
        result.members.push_back({{}, buffer(length)});
    }

    package_protection protection(layout.protection);
    auto initialized = protection.initialize();
    if (const auto* error = initialized.error_if())
    {
        return bundle_result<package>::failure(*error);
    }

    auto manifest = serialize(layout, std::span(result.members), protection);
    if (const auto* error = manifest.error_if())
    {
        return bundle_result<package>::failure(*error);
    }

    result.manifest = std::move(*manifest.value_if());
    auto signed_manifest = protection.sign(result.manifest);
    if (const auto* error = signed_manifest.error_if())
    {
        return bundle_result<package>::failure(*error);
    }

    auto verified = verify(result, layout, protection);
    if (const auto* error = verified.error_if())
    {
        return bundle_result<package>::failure(*error);
    }

    return bundle_result<package>::success(std::move(result));
}

/// @brief Check the caller-owned candidate against the expected build.
bundle_status validate(const package& candidate, const assets::catalog& snapshot,
                       std::span<const assets::asset_ref> roots, std::span<const payload> inputs,
                       const options& profile)
{
    /// @brief Reconstruct expected routes and transforms from trusted build inputs.
    plan layout{profile};
    auto ready = layout.prepare(snapshot, roots, inputs, profile);
    if (!ready.has_value())
    {
        return ready;
    }

    package_protection protection(layout.protection);
    auto initialized = protection.initialize(candidate.manifest);
    if (!initialized.has_value())
    {
        return initialized;
    }

    return verify(candidate, layout, protection);
}
} // namespace atlas::asset_bundles
