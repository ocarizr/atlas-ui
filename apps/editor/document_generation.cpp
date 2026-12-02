/** @file @brief Generator settings use ordinary validated document history. */
#include "document_session.hpp"
#include <algorithm>
#include <tuple>

namespace atlas::editor
{
namespace
{
/// @brief Compare complete descriptors without allocating or serializing them.
auto values(const ui_content::generation_definition& value)
{
    return std::tie(value.entry_template, value.model, value.collection, value.policy.capacity,
                    value.policy.count, value.policy.empty);
}
} // namespace

/// @brief Validate a private preview before retaining one history entry.
bool document_session::set_generation(std::optional<ui_content::generation_definition> definition)
{
    auto candidate = document();
    const auto node = std::ranges::find(candidate.elements, selected(), &ui_content::element::id);
    if (node->generation.has_value() == definition.has_value() &&
        (!definition || values(*node->generation) == values(*definition)))
    {
        return false;
    }

    const auto selection = std::string{selected()};
    node->generation = std::move(definition);
    restore(std::move(candidate));
    select(selection);
    return true;
}

/// @brief Read collection routes from the preview models, including prepared models.
std::vector<std::pair<std::string, std::string>> document_session::generation_sources() const
{
    std::vector<std::pair<std::string, std::string>> result;
    for (const auto& context : document().models)
    {
        try
        {
            for (const auto& collection :
                 preview_->model(context.name).description().describe().collections)
            {
                result.emplace_back(context.name, collection.name);
            }
        }
        catch (const std::out_of_range&)
        {
            // A missing-asset placeholder has no models to offer.
            continue;
        }
    }

    return result;
}

/// @brief Copy read-only identities without exposing mutable preview ownership.
std::vector<ui_content::entry_ticket> document_session::generation_entries() const
{
    const auto node = std::ranges::find(document().elements, selected(), &ui_content::element::id);
    if (!node->generation || !preview_->generated_revision())
    {
        return {};
    }

    try
    {
        const auto entries = preview_->generated().entries(preview_->generation_host(selected()));
        return {entries.begin(), entries.end()};
    }
    catch (const std::out_of_range&)
    {
        return {};
    }
}
} // namespace atlas::editor
