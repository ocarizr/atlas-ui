/** @file @brief Validate and publish one immutable typed asset catalog. */
#include "catalog_limits.hpp"
#include <algorithm>
#include <atlas/assets/catalog.hpp>
#include <optional>
#include <set>

namespace atlas::assets
{
namespace
{
using rejection = std::optional<catalog_error>; ///< First invalid field, edge or record.

/// @brief Format IDs already validated during record admission.
std::string label(asset_id id)
{
    auto text = try_format_id(id);
    return text.has_value() ? std::move(*text.value_if()) : "<invalid ID>";
}

/// @brief Bound authoring keys and portable locator components to a stable alphabet.
bool token(std::string_view value, std::size_t limit)
{
    return !value.empty() && value.size() <= limit &&
           value.find_first_not_of(
               "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") ==
               std::string_view::npos;
}

/// @brief Portable paths use ASCII, so collision checks are independent of locale.
std::string fold_ascii(std::string_view value)
{
    std::string folded{value};
    std::ranges::transform(folded, folded.begin(),
                           [](char letter)
                           {
                               return letter >= 'A' && letter <= 'Z'
                                          ? static_cast<char>(letter - 'A' + 'a')
                                          : letter;
                           });
    return folded;
}

/// @brief Block DOS aliases even when followed by an extension.
bool reserved_device(std::string_view segment)
{
    const auto stem = segment.substr(0, segment.find('.'));
    return stem == "con" || stem == "prn" || stem == "aux" || stem == "nul" ||
           (stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) &&
            stem.back() >= '0' && stem.back() <= '9');
}

/// @brief Reject alternate separators, dot segments, ADS and device paths before mounting.
rejection validate_path(std::string_view path, std::string& folded)
{
    if (path.empty() || path.size() > 512)
    {
        return catalog_error{catalog_errc::invalid_path, "Invalid asset source path length"};
    }

    folded = fold_ascii(path);
    std::string_view tail = folded;
    while (true)
    {
        const auto slash = tail.find('/');
        const auto segment = tail.substr(0, slash);
        if (!token(segment, 255) || segment.ends_with('.') || reserved_device(segment))
        {
            return catalog_error{catalog_errc::invalid_path,
                                 "Invalid asset source path: " + std::string{path}};
        }

        if (slash == std::string_view::npos)
        {
            return {};
        }

        tail.remove_prefix(slash + 1);
    }
}

/// @brief Locate a persistent ID in the canonical sorted record array.
auto find_record(const std::vector<asset_record>& records, asset_id id)
{
    return std::ranges::lower_bound(records, id, {},
                                    [](const auto& record)
                                    {
                                        return record.reference.id;
                                    });
}

} // namespace

/// @brief Preserve missing and wrong-type distinctions at existing consumer boundaries.
asset_info catalog::resolve(asset_ref reference) const
{
    const auto result = try_resolve(reference);
    return result.has_value() ? *result.value_if() : asset_info{};
}

namespace
{
/// @brief Distinguish missing assets, invalid tags and stale reference types.
catalog_result<const asset_record*> lookup(const std::vector<asset_record>& records,
                                           asset_ref reference)
{
    /// @brief Represent a borrowed record or an explicit lookup failure.
    using answer = catalog_result<const asset_record*>;
    const auto match = find_record(records, reference.id);
    if (match == records.end() || match->reference.id != reference.id)
    {
        auto name = try_format_id(reference.id);
        if (auto* error = name.error_if())
        {
            return answer::failure(std::move(*error));
        }

        return answer::failure(
            catalog_error{catalog_errc::missing, "Missing asset: " + *name.value_if()});
    }

    if (match->reference.type != reference.type)
    {
        auto expected = try_format_type(reference.type);
        if (auto* error = expected.error_if())
        {
            return answer::failure(std::move(*error));
        }

        const auto actual = try_format_type(match->reference.type);
        return answer::failure(catalog_error{catalog_errc::type_mismatch,
                                             "Asset type mismatch for " + label(reference.id) +
                                                 ": expected " + std::string{*expected.value_if()} +
                                                 ", found " + std::string{*actual.value_if()}});
    }

    return answer::success(&*match);
}

/// @brief Canonicalize per-record edges and reject duplicate IDs or role names.
rejection canonicalize_links(asset_record& record)
{
    std::ranges::sort(record.dependencies);
    if (std::ranges::adjacent_find(record.dependencies, {}, &asset_ref::id) !=
        record.dependencies.end())
    {
        return catalog_error{catalog_errc::invalid_metadata,
                             "Duplicate asset dependency in " + label(record.reference.id)};
    }

    std::ranges::sort(record.products, {}, &derived_product::role);
    std::string_view prior;
    for (const auto& product : record.products)
    {
        if (!token(product.role, 64) || product.role == prior ||
            product.target.id == record.reference.id)
        {
            return catalog_error{catalog_errc::invalid_metadata,
                                 "Invalid or duplicate derived product in " +
                                     label(record.reference.id)};
        }

        prior = product.role;
    }

    return {};
}

/// @brief Validate namespace ownership, source uniqueness and bounded metadata before graph work.
rejection canonicalize_records(catalog_document& draft)
{
    if (draft.space == namespace_id{})
    {
        return catalog_error{catalog_errc::invalid_identity, "Asset namespace must be nonzero"};
    }

    if (!draft.next_local || draft.records.size() > detail::max_records)
    {
        return catalog_error{catalog_errc::invalid_metadata,
                             "Invalid asset catalog watermark or record capacity"};
    }

    auto& records = draft.records;
    std::ranges::sort(records, {},
                      [](const auto& record)
                      {
                          return record.reference.id;
                      });
    std::set<std::pair<std::string, std::string>> locations;
    std::uint64_t previous = 0;
    std::size_t links = 0;
    for (auto& record : records)
    {
        const auto id = record.reference.id;
        if (id.space != draft.space || !id.local || id.local >= draft.next_local ||
            id.local == previous)
        {
            return catalog_error{catalog_errc::invalid_identity,
                                 "Foreign, duplicate or unallocated asset identity"};
        }

        previous = id.local;
        if (!record.source_hash.empty() &&
            (record.source_hash.size() != 64 ||
             record.source_hash.find_first_not_of("0123456789abcdef") != std::string::npos))
        {
            return catalog_error{catalog_errc::invalid_metadata, "Invalid SHA-256 source hash"};
        }

        auto type = try_format_type(record.reference.type);
        if (auto* error = type.error_if())
        {
            return std::move(*error);
        }

        if (!record.revision || !record.importer_version || !record.settings_version ||
            !token(record.source.root, 64) || !token(record.importer, 64))
        {
            return catalog_error{catalog_errc::invalid_metadata,
                                 "Invalid revision, root or importer in " + label(id)};
        }

        std::string folded;
        if (auto error = validate_path(record.source.path, folded))
        {
            return error;
        }

        if (!locations.emplace(record.source.root, std::move(folded)).second)
        {
            return catalog_error{catalog_errc::invalid_path,
                                 "Duplicate asset source locator: " + record.source.path};
        }

        if (record.dependencies.size() > detail::max_record_links ||
            record.products.size() > detail::max_record_links - record.dependencies.size())
        {
            return catalog_error{catalog_errc::invalid_metadata,
                                 "Asset record link limit exceeded"};
        }

        links += record.dependencies.size() + record.products.size();
        if (links > detail::max_catalog_links)
        {
            return catalog_error{catalog_errc::invalid_metadata,
                                 "Asset catalog link limit exceeded"};
        }

        if (auto error = canonicalize_links(record))
        {
            return error;
        }
    }

    return {};
}

/// @brief Retain the checked cause and identify the author of a broken link.
catalog_result<const asset_record*> check_link(const std::vector<asset_record>& records,
                                               asset_ref link, asset_id owner)
{
    auto match = lookup(records, link);
    if (auto* error = match.error_if())
    {
        error->message = "Asset " + label(owner) + ": " + error->message;
    }

    return match;
}

/// @brief Prove dependency closure with an iterative topological pass, even for deep graphs.
rejection validate_graph(const std::vector<asset_record>& records)
{
    std::vector<std::size_t> incoming(records.size());
    for (const auto& record : records)
    {
        for (const auto& link : record.dependencies)
        {
            auto target = check_link(records, link, record.reference.id);
            if (auto* error = target.error_if())
            {
                return std::move(*error);
            }

            ++incoming[static_cast<std::size_t>(*target.value_if() - records.data())];
        }

        for (const auto& product : record.products)
        {
            auto target = check_link(records, product.target, record.reference.id);
            if (auto* error = target.error_if())
            {
                return std::move(*error);
            }
        }
    }

    std::vector<std::size_t> ready;
    ready.reserve(records.size());
    for (std::size_t i = 0; i < records.size(); ++i)
    {
        if (!incoming[i])
        {
            ready.push_back(i);
        }
    }

    for (std::size_t i = 0; i < ready.size(); ++i)
    {
        for (const auto& link : records[ready[i]].dependencies)
        {
            const auto index =
                static_cast<std::size_t>(find_record(records, link.id) - records.begin());
            if (--incoming[index] == 0)
            {
                ready.push_back(index);
            }
        }
    }

    if (ready.size() != records.size())
    {
        const auto blocked = std::ranges::find_if(incoming,
                                                  [](auto count)
                                                  {
                                                      return count != 0;
                                                  });
        const auto index = static_cast<std::size_t>(blocked - incoming.begin());
        return catalog_error{catalog_errc::cycle, "Asset dependency cycle involving " +
                                                      label(records[index].reference.id)};
    }

    return {};
}
} // namespace

/// @brief Only compilation creates an immutable snapshot.
catalog::catalog(std::shared_ptr<const catalog_document> snapshot) : snapshot_(std::move(snapshot))
{
}

namespace detail
{
/// @brief Construct an immutable snapshot after all checks have succeeded.
struct catalog_builder
{
    /// @brief Transfer the validated document to shared, immutable storage.
    static catalog publish(catalog_document draft)
    {
        return catalog{std::make_shared<const catalog_document>(std::move(draft))};
    }

    /// @brief Preserve an invalid snapshot for direct callers that do not need diagnostics.
    static catalog snapshot_or_empty(catalog_result<catalog> result)
    {
        return result.has_value() ? std::move(*result.value_if()) : catalog{nullptr};
    }
};
} // namespace detail

namespace
{
/// @brief Share validation and diagnostics across both publication interfaces.
rejection prepare_snapshot(catalog_document& draft, const diagnostics::services& sinks)
{
    diagnostics::operation_measurement scope{sinks, {"catalog.compile", "assets.cpu"}};
    auto issue = canonicalize_records(draft);
    if (!issue)
    {
        issue = validate_graph(draft.records);
    }

    if (issue)
    {
        scope.fail();
    }

    return issue;
}
} // namespace

/// @brief Canonicalize and validate all metadata before publishing any snapshot.
catalog_result<catalog> try_compile(catalog_document draft, const diagnostics::services& sinks)
{
    if (auto error = prepare_snapshot(draft, sinks))
    {
        return catalog_result<catalog>::failure(std::move(*error));
    }

    return catalog_result<catalog>::success(detail::catalog_builder::publish(std::move(draft)));
}

/// @brief Parse strict XML for consumers using the original authoring API.
catalog read_xml(xml_source source, const diagnostics::services& sinks)
{
    return detail::catalog_builder::snapshot_or_empty(try_read_xml(source, sinks));
}

/// @brief Keep rejected drafts out of immutable snapshots.
catalog catalog::compile(catalog_document draft, const diagnostics::services& sinks)
{
    if (prepare_snapshot(draft, sinks))
    {
        return catalog{nullptr};
    }

    return detail::catalog_builder::publish(std::move(draft));
}

/// @brief Resolve metadata without exposing the authoring locator.
catalog_result<asset_info> catalog::try_resolve(asset_ref reference) const
{
    if (!valid())
    {
        return catalog_result<asset_info>::failure(
            catalog_error{catalog_errc::invalid_metadata, "Invalid catalog snapshot"});
    }

    auto match = lookup(snapshot_->records, reference);
    if (auto* error = match.error_if())
    {
        return catalog_result<asset_info>::failure(std::move(*error));
    }

    const auto& record = **match.value_if();
    return catalog_result<asset_info>::success(
        asset_info{record.reference, record.revision, record.byte_size});
}

/// @brief Borrow canonical authoring metadata through the snapshot lifetime.
const catalog_document& catalog::document() const noexcept
{
    static const catalog_document empty{};
    return valid() ? *snapshot_ : empty;
}
} // namespace atlas::assets
