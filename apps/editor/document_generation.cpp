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
                    value.policy.count, value.policy.empty, value.policy.virtualization);
}
} // namespace

/// @brief Validate a private preview before retaining one history entry.
bool document_session::set_generation(std::optional<ui_content::generation_definition> definition)
{
    auto candidate = document();
    const auto node = std::ranges::find(candidate.elements, selected(), &ui_content::element::id);
    const auto& previous = node->generation;
    if ((!previous && !definition) ||
        (previous && definition && values(*previous) == values(*definition)))
    {
        return false;
    }

    const auto selection = std::string{selected()};
    const bool was_virtual = previous && previous->policy.virtualization.has_value();
    const bool will_virtualize = definition && definition->policy.virtualization.has_value();
    if (will_virtualize && std::holds_alternative<ui::vertical_layout>(node->panel))
    {
        node->panel = ui::scroll_layout{};
    }
    else if (!will_virtualize && was_virtual)
    {
        node->panel = ui::vertical_layout{};
    }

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

/// @brief Preview measurement changes no authored document revision or persistence state.
void document_session::measure_preview(const ui::layout_snapshot& geometry)
{
    (void)preview_->measure_generated(geometry);
}

/// @brief Counters distinguish the complete logical source from bounded physical realization.
ui_content::generation_statistics document_session::generation_statistics() const
{
    const auto node = std::ranges::find(document().elements, selected(), &ui_content::element::id);
    if (!node->generation || !preview_->generated_revision())
    {
        return {};
    }

    return preview_->generated().statistics(preview_->generation_host(selected()));
}

/// @brief Typed height selection never offers text or boolean item fields.
std::vector<std::string>
document_session::generation_height_fields(const ui_content::generation_definition& source) const
{
    std::vector<std::string> result;
    try
    {
        const auto& schema = preview_->model(source.model).description();
        for (const auto& field :
             schema.describe().collections.at(schema.collection(source.collection).index).fields)
        {
            if (mvvm::type_of(field.initial) == mvvm::value_type::integer ||
                mvvm::type_of(field.initial) == mvvm::value_type::number)
            {
                result.push_back(field.name);
            }
        }
    }
    catch (const std::out_of_range&)
    {
        return {};
    }

    return result;
}
} // namespace atlas::editor
