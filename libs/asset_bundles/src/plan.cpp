/** @file @brief Snapshot closure, prepared dependency and placement checks. */
#include "plan.hpp"
#include <algorithm>
#include <atlas/mvvm_content/prepared.hpp>
#include <atlas/ui_content/palette.hpp>
#include <atlas/ui_content/prepared.hpp>
#include <set>
#include <zstd.h>

namespace atlas::asset_bundles::detail
{
namespace
{
using namespace assets;

/// @brief Traverse shared dependencies once, optionally retaining named products.
std::set<asset_ref> closure(const catalog& snapshot, std::span<const asset_ref> roots,
                            bool products)
{
    std::set<asset_ref> seen;
    std::vector<asset_ref> pending(roots.begin(), roots.end());
    while (!pending.empty())
    {
        auto ref = pending.back();
        pending.pop_back();
        if (!seen.insert(ref).second)
        {
            continue;
        }

        const auto& records = snapshot.document().records;
        const auto found = std::ranges::lower_bound(records, ref, {}, &asset_record::reference);
        require(found != records.end() && found->reference == ref,
                "Missing or mistyped bundle root");
        const auto& record = *found;
        pending.insert(pending.end(), record.dependencies.begin(), record.dependencies.end());
        if (products)
        {
            for (const auto& product : record.products)
            {
                pending.push_back(product.target);
            }
        }
    }

    return seen;
}

/// @brief Embedded revisions must be reachable by required edges without product shortcuts.
void verify_dependencies(const catalog& snapshot, asset_ref root,
                         std::span<const ui_content::prepared_dependency> dependencies)
{
    auto allowed = closure(snapshot, {&root, 1}, false);
    for (const auto& dependency : dependencies)
    {
        require(allowed.erase(dependency.source) == 1 &&
                    snapshot.resolve(dependency.source).revision == dependency.revision,
                "Stale or undeclared prepared dependency");
    }

    require(!allowed.contains(root), "Missing prepared source");
}

/// @brief Decode with the existing type-specific codec before admitting prepared bytes.
std::uint32_t schema_version(const catalog& snapshot, const payload& input, const plan& result)
{
    auto ref = input.source;
    auto bytes = input.bytes;
    if (input.form == representation::original)
    {
        require(bytes.size() == snapshot.resolve(ref).byte_size, "Original asset extent mismatch");
        return 1;
    }

    require(input.form == representation::prepared && bytes.size() >= 6,
            "Invalid prepared envelope");
    if (is_ui(ref.type))
    {
        auto view = ui_content::decode_prepared(bytes);
        require(view.source == ref, "Wrong prepared view");
        verify_dependencies(snapshot, ref, view.dependencies);
    }
    else if (ref.type == asset_type::flow)
    {
        auto flow = ui_content::decode_prepared_flow(bytes);
        require(flow.source.source == ref, "Wrong prepared flow");
        verify_dependencies(snapshot, ref, ui_content::flow_dependencies(flow));
        for (const auto& screen : flow.screens)
        {
            const auto& selected = result.assets.at(screen.source.id).input;
            require(selected.form == representation::prepared &&
                        ui_content::decode_prepared(selected.bytes).dependencies ==
                            screen.dependencies,
                    "Prepared flow screen mismatch");
        }
    }
    else if (ref.type == asset_type::view_model)
    {
        (void)mvvm_content::decode_prepared(bytes);
    }
    else if (ref.type == asset_type::palette)
    {
        (void)ui_content::decode_palette(bytes);
    }
    else
    {
        throw std::invalid_argument("Unsupported prepared asset type");
    }

    return std::to_integer<std::uint32_t>(bytes[4]) |
           (std::to_integer<std::uint32_t>(bytes[5]) << 8);
}

/// @brief Use a frame only if its stored representation saves at least 5% and 16 bytes.
buffer compress_chunk(compression codec, asset_type type, std::span<const std::byte> source,
                      buffer& scratch)
{
    const auto plain = encoded_size(source.size());
    if (codec == compression::none || type == asset_type::video || type == asset_type::audio ||
        plain <= 16)
    {
        return {};
    }

    scratch.resize(ZSTD_compressBound(source.size()));
    const auto size =
        ZSTD_compress(scratch.data(), scratch.size(), source.data(), source.size(), 3);
    require(!ZSTD_isError(size), "Zstandard bundle compression failed");
    const auto saved = std::max<std::size_t>(16, (plain + 19) / 20);
    if (encoded_size(size) > plain - saved)
    {
        return {};
    }

    const auto frame = std::span(scratch).first(size);
    return {frame.begin(), frame.end()};
}

/// @brief Visit contexts lexically and break ties by persistent identity.
void place(plan& result, const options& profile)
{
    require(profile.chunk_bytes > 0 && profile.chunk_bytes <= 1048576 &&
                profile.member_bytes >= header_size,
            "Invalid bundle profile");
    require(profile.codec == compression::none || profile.codec == compression::zstd,
            "Unsupported bundle compression codec");
    const auto& protection = result.protection;
    const auto encrypted = protection.algorithm != asset_crypto::suite::none;
    require(encrypted ? asset_crypto::supported(protection.algorithm) && protection.default_key &&
                            bool(protection.keys)
                      : !protection.default_key && protection.type_keys.empty(),
            "Invalid bundle encryption profile");
    for (const auto& assignment : protection.type_keys)
    {
        require(assignment.second != 0, "Invalid bundle encryption key assignment");
    }

    std::multimap<std::string_view, entry*> order;
    for (auto& [id, item] : result.assets)
    {
        order.emplace(item.input.context, &item);
    }

    std::string_view previous;
    std::size_t total = 0;
    std::size_t count = 0;
    buffer scratch;
    for (auto [context, item] : order)
    {
        auto rest = item->input.bytes;
        const auto key = protection.type_keys.find(item->input.source.type);
        const auto key_id =
            key == protection.type_keys.end() ? protection.default_key : key->second;
        while (!rest.empty())
        {
            require(++count <= 65536, "Bundle chunk limit exceeded");
            auto part = rest.first(
                std::min<std::size_t>(rest.size(), static_cast<std::size_t>(profile.chunk_bytes)));
            auto frame = compress_chunk(profile.codec, item->input.source.type, part, scratch);
            const auto stored = encoded_size((frame.empty() ? part.size() : frame.size()) +
                                             (encrypted ? asset_crypto::tag_bytes : 0));
            require(stored <= profile.member_bytes - header_size, "Chunk exceeds member ceiling");
            auto start =
                result.lengths.empty() ? 0U : (result.lengths.back() + 15U) & ~std::size_t{15};
            if (result.lengths.empty() || previous != context ||
                start > profile.member_bytes - stored)
            {
                require(result.lengths.size() < 4096, "Bundle member limit exceeded");
                result.lengths.push_back(header_size);
                total += header_size;
                start = header_size;
            }

            total += start + stored - result.lengths.back();
            require(total <= 268435456, "Bundle output budget exceeded");
            result.compressed |= !frame.empty();
            item->chunks.push_back({item->input.bytes.size() - rest.size(), part,
                                    result.lengths.size() - 1, start, stored,
                                    start - result.lengths.back(), std::move(frame), key_id});
            result.lengths.back() = start + stored;
            previous = context;
            rest = rest.subspan(part.size());
        }
    }

    if (result.lengths.empty())
    {
        result.lengths.push_back(header_size);
    }
}
} // namespace

/// @brief Validate the closure and preflight physical allocation.
plan::plan(const assets::catalog& snapshot, std::span<const assets::asset_ref> roots,
           std::span<const payload> inputs, const options& profile)
    : protection{profile.protection}
{
    const auto& records = snapshot.document().records;
    require(!roots.empty() && roots.size() <= records.size() && inputs.size() <= records.size(),
            "Invalid bundle selection");
    require(std::set<assets::asset_ref>(roots.begin(), roots.end()).size() == roots.size(),
            "Duplicate bundle root");
    auto required = closure(snapshot, roots, true);

    for (const auto& input : inputs)
    {
        require(input.context.size() <= 64 && required.erase(input.source) == 1,
                "Duplicate or unexpected bundle input");
        const auto& record =
            *std::ranges::lower_bound(records, input.source, {}, &assets::asset_record::reference);
        require(input.revision == record.revision, "Stale bundle input");
        assets.emplace(input.source.id, entry{record, input});
    }

    require(required.empty(), "Missing bundle input");
    place(*this, profile);
    for (auto& [id, item] : assets)
    {
        item.schema = schema_version(snapshot, item.input, *this);
    }
}
} // namespace atlas::asset_bundles::detail
