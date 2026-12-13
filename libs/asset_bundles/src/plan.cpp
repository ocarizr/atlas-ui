/** @file @brief Snapshot closure, prepared dependency and placement checks. */
#include "plan.hpp"
#include <algorithm>
#include <atlas/mvvm_content/prepared.hpp>
#include <atlas/ui_content/palette.hpp>
#include <atlas/ui_content/prepared.hpp>
#include <set>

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

/// @brief Visit contexts lexically and break ties by persistent identity.
void place(plan& result, options profile)
{
    require(profile.chunk_bytes > 0 && profile.chunk_bytes <= 1048576 &&
                profile.member_bytes >= header_size,
            "Invalid bundle profile");
    std::multimap<std::string_view, entry*> order;
    for (auto& [id, item] : result.assets)
    {
        order.emplace(item.input.context, &item);
    }

    std::string_view previous;
    std::size_t total = 0;
    std::size_t count = 0;
    for (auto [context, item] : order)
    {
        auto rest = item->input.bytes;
        while (!rest.empty())
        {
            require(++count <= 65536, "Bundle chunk limit exceeded");
            auto part = rest.first(
                std::min<std::size_t>(rest.size(), static_cast<std::size_t>(profile.chunk_bytes)));
            const auto stored = ((part.size() + 2) / 3) * 4;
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
            item->chunks.push_back({item->input.bytes.size() - rest.size(), part,
                                    result.lengths.size() - 1, start, stored,
                                    start - result.lengths.back()});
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
           std::span<const payload> inputs, options profile)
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
