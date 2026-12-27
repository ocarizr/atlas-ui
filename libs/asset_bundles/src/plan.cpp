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
bundle_status closure(std::set<asset_ref>& seen, const catalog& snapshot,
                      std::span<const asset_ref> roots, bool products)
{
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
        if (!(found != records.end() && found->reference == ref))
        {
            return bundle_status::failure(
                bundle_error{bundle_errc::selection, "Missing or mistyped bundle root"});
        }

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

    return bundle_status::success();
}

/// @brief Embedded revisions must be reachable by required edges without product shortcuts.
bundle_status verify_dependencies(const catalog& snapshot, asset_ref root,
                                  std::span<const ui_content::prepared_dependency> dependencies)
{
    std::set<asset_ref> allowed;
    auto reachable = closure(allowed, snapshot, {&root, 1}, false);
    if (!reachable.has_value())
    {
        return reachable;
    }

    for (const auto& dependency : dependencies)
    {
        if (!(allowed.erase(dependency.source) == 1 &&
              snapshot.resolve(dependency.source).revision == dependency.revision))
        {
            return bundle_status::failure(
                bundle_error{bundle_errc::payload, "Stale or undeclared prepared dependency"});
        }
    }

    if (!(!allowed.contains(root)))
    {
        return bundle_status::failure(
            bundle_error{bundle_errc::payload, "Missing prepared source"});
    }

    return bundle_status::success();
}

/// @brief Check the prepared flow's dependency closure against every selected screen.
bundle_status validate_flow(const catalog& snapshot, const entry& item, const plan& result)
{
    const auto ref = item.input.source;
    const auto bytes = item.input.bytes;
    auto flow = ui_content::try_decode_prepared_flow(bytes);
    if (!flow || flow->source.source != ref)
    {
        return bundle_status::failure(bundle_error{bundle_errc::payload, "Wrong prepared flow"});
    }

    const auto dependencies = ui_content::flow_dependencies(*flow);
    if (!dependencies)
    {
        return bundle_status::failure(
            bundle_error{bundle_errc::payload, "Invalid prepared flow dependencies"});
    }

    auto checked = verify_dependencies(snapshot, ref, *dependencies);
    if (!checked.has_value())
    {
        return checked;
    }

    for (const auto& screen : flow->screens)
    {
        const auto found = result.assets.find(screen.source.id);
        if (!(found != result.assets.end()))
        {
            return bundle_status::failure(
                bundle_error{bundle_errc::payload, "Missing prepared screen"});
        }

        const auto& selected = found->second.input;
        auto decoded = ui_content::try_decode_prepared(selected.bytes);
        if (!(selected.form == representation::prepared && decoded &&
              decoded->dependencies == screen.dependencies))
        {
            return bundle_status::failure(
                bundle_error{bundle_errc::payload, "Prepared flow screen mismatch"});
        }
    }

    return bundle_status::success();
}

/// @brief Decode with the existing type-specific codec before admitting prepared bytes.
bundle_status validate_payload(const catalog& snapshot, entry& item, const plan& result)
{
    const auto& input = item.input;
    auto ref = input.source;
    auto bytes = input.bytes;
    if (input.form == representation::original)
    {
        if (!(bytes.size() == item.record.byte_size))
        {
            return bundle_status::failure(
                bundle_error{bundle_errc::payload, "Original asset extent mismatch"});
        }

        return bundle_status::success();
    }

    if (!(input.form == representation::prepared && bytes.size() >= 6))
    {
        return bundle_status::failure(
            bundle_error{bundle_errc::payload, "Invalid prepared envelope"});
    }

    if (is_ui(ref.type))
    {
        auto decoded = ui_content::try_decode_prepared(bytes);
        if (!(decoded.has_value()))
        {
            return bundle_status::failure(
                bundle_error{bundle_errc::payload, "Invalid prepared view"});
        }

        const auto& view = *decoded;
        if (!(view.source == ref))
        {
            return bundle_status::failure(
                bundle_error{bundle_errc::payload, "Wrong prepared view"});
        }

        auto checked = verify_dependencies(snapshot, ref, view.dependencies);
        if (!checked.has_value())
        {
            return checked;
        }
    }
    else if (ref.type == asset_type::flow)
    {
        auto checked = validate_flow(snapshot, item, result);
        if (!checked.has_value())
        {
            return checked;
        }
    }
    else if (ref.type == asset_type::view_model)
    {
        if (!(mvvm_content::try_decode_prepared(bytes).has_value()))
        {
            return bundle_status::failure(
                bundle_error{bundle_errc::payload, "Invalid prepared view model"});
        }
    }
    else if (ref.type == asset_type::palette)
    {
        if (!ui_content::try_decode_palette(bytes))
        {
            return bundle_status::failure(
                bundle_error{bundle_errc::payload, "Invalid prepared palette"});
        }
    }
    else
    {
        return bundle_status::failure(
            bundle_error{bundle_errc::payload, "Unsupported prepared asset type"});
    }

    item.schema =
        std::to_integer<std::uint32_t>(bytes[4]) | (std::to_integer<std::uint32_t>(bytes[5]) << 8);
    return bundle_status::success();
}

/// @brief Use a frame only if its stored representation saves at least 5% and 16 bytes.
bundle_result<buffer> compress_chunk(compression codec, asset_type type,
                                     std::span<const std::byte> source, buffer& scratch)
{
    const auto plain = encoded_size(source.size());
    if (codec == compression::none || type == asset_type::video || type == asset_type::audio ||
        plain <= 16)
    {
        return bundle_result<buffer>::success();
    }

    scratch.resize(ZSTD_compressBound(source.size()));
    const auto size =
        ZSTD_compress(scratch.data(), scratch.size(), source.data(), source.size(), 3);
    if (!(!ZSTD_isError(size)))
    {
        return bundle_result<buffer>::failure(
            bundle_error{bundle_errc::placement, "Zstandard bundle compression failed"});
    }

    const auto saved = std::max<std::size_t>(16, (plain + 19) / 20);
    if (encoded_size(size) > plain - saved)
    {
        return bundle_result<buffer>::success();
    }

    const auto frame = std::span(scratch).first(size);
    return bundle_result<buffer>::success(buffer{frame.begin(), frame.end()});
}

/// @brief Reject invalid storage and protection settings before reserving any members.
bundle_status validate_profile(const options& profile, const encryption& protection)
{
    if (!(profile.chunk_bytes > 0 && profile.chunk_bytes <= 1048576 &&
          profile.member_bytes >= header_size))
    {
        return bundle_status::failure(
            bundle_error{bundle_errc::placement, "Invalid bundle profile"});
    }

    if (!(profile.codec == compression::none || profile.codec == compression::zstd))
    {
        return bundle_status::failure(
            bundle_error{bundle_errc::placement, "Unsupported bundle compression codec"});
    }

    const auto encrypted = protection.algorithm != asset_crypto::suite::none;
    if (!(encrypted ? asset_crypto::supported(protection.algorithm) && protection.default_key &&
                          bool(protection.keys)
                    : !protection.default_key && protection.type_keys.empty()))
    {
        return bundle_status::failure(
            bundle_error{bundle_errc::placement, "Invalid bundle encryption profile"});
    }

    for (const auto& assignment : protection.type_keys)
    {
        if (!(assignment.second != 0))
        {
            return bundle_status::failure(
                bundle_error{bundle_errc::placement, "Invalid bundle encryption key assignment"});
        }
    }

    return bundle_status::success();
}

/// @brief Visit contexts lexically and break ties by persistent identity.
bundle_status place(plan& result, const options& profile)
{
    const auto& protection = result.protection;
    auto checked = validate_profile(profile, protection);
    if (!checked.has_value())
    {
        return checked;
    }

    const auto encrypted = protection.algorithm != asset_crypto::suite::none;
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
            if (!(++count <= 65536))
            {
                return bundle_status::failure(
                    bundle_error{bundle_errc::placement, "Bundle chunk limit exceeded"});
            }

            auto part = rest.first(
                std::min<std::size_t>(rest.size(), static_cast<std::size_t>(profile.chunk_bytes)));
            auto compressed = compress_chunk(profile.codec, item->input.source.type, part, scratch);
            if (const auto* error = compressed.error_if())
            {
                return bundle_status::failure(*error);
            }

            auto& frame = *compressed.value_if();
            const auto stored = encoded_size((frame.empty() ? part.size() : frame.size()) +
                                             (encrypted ? asset_crypto::tag_bytes : 0));
            if (!(stored <= profile.member_bytes - header_size))
            {
                return bundle_status::failure(
                    bundle_error{bundle_errc::placement, "Chunk exceeds member ceiling"});
            }

            auto start =
                result.lengths.empty() ? 0U : (result.lengths.back() + 15U) & ~std::size_t{15};
            if (result.lengths.empty() || previous != context ||
                start > profile.member_bytes - stored)
            {
                if (!(result.lengths.size() < 4096))
                {
                    return bundle_status::failure(
                        bundle_error{bundle_errc::placement, "Bundle member limit exceeded"});
                }

                result.lengths.push_back(header_size);
                total += header_size;
                start = header_size;
            }

            total += start + stored - result.lengths.back();
            if (!(total <= 268435456))
            {
                return bundle_status::failure(
                    bundle_error{bundle_errc::placement, "Bundle output budget exceeded"});
            }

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

    return bundle_status::success();
}
} // namespace

/// @brief Validate the closure and preflight physical allocation.
bundle_status plan::prepare(const assets::catalog& snapshot,
                            std::span<const assets::asset_ref> roots,
                            std::span<const payload> inputs, const options& profile)
{
    const auto& records = snapshot.document().records;
    if (!(!roots.empty() && roots.size() <= records.size() && inputs.size() <= records.size()))
    {
        return bundle_status::failure(
            bundle_error{bundle_errc::selection, "Invalid bundle selection"});
    }

    if (!(std::set<assets::asset_ref>(roots.begin(), roots.end()).size() == roots.size()))
    {
        return bundle_status::failure(
            bundle_error{bundle_errc::selection, "Duplicate bundle root"});
    }

    std::set<assets::asset_ref> required;
    auto selected = closure(required, snapshot, roots, true);
    if (!selected.has_value())
    {
        return selected;
    }

    for (const auto& input : inputs)
    {
        if (!(input.context.size() <= 64 && required.erase(input.source) == 1))
        {
            return bundle_status::failure(
                bundle_error{bundle_errc::selection, "Duplicate or unexpected bundle input"});
        }

        const auto& record =
            *std::ranges::lower_bound(records, input.source, {}, &assets::asset_record::reference);
        if (!(input.revision == record.revision))
        {
            return bundle_status::failure(
                bundle_error{bundle_errc::selection, "Stale bundle input"});
        }

        assets.emplace(input.source.id, entry{record, input});
    }

    if (!(required.empty()))
    {
        return bundle_status::failure(bundle_error{bundle_errc::selection, "Missing bundle input"});
    }

    auto placed = place(*this, profile);
    if (!placed.has_value())
    {
        return placed;
    }

    for (auto& [id, item] : assets)
    {
        auto status = validate_payload(snapshot, item, *this);
        if (!status.has_value())
        {
            return status;
        }
    }

    return bundle_status::success();
}
} // namespace atlas::asset_bundles::detail
