/** @file @brief Intersect authored selections and commit a parsed draft in one revision. */
#include "designer_authoring.hpp"
#include "designer_inspector_fields.hpp"
#include "editor_text_field.hpp"
#include <algorithm>

namespace atlas::editor
{
namespace designer_inspector
{
/// @brief Authored values are independent of preview handles.
using element = ui_content::element;

/// @brief Resolve the primary authored selection.
const element& selected_element(const document_session& session)
{
    return *std::ranges::find(session.document().elements, session.selected(), &element::id);
}

/// @brief Intersect field availability and identify differing selected values.
std::vector<field> common_fields(const document_session& session, std::string_view section,
                                 std::span<const std::string> selected_ids)
{
    auto fields = fields_for(session, selected_element(session), section);
    for (const auto& id : selected_ids)
    {
        const auto& elements = session.document().elements;
        const auto node = std::ranges::find(elements, id, &element::id);
        if (node == elements.end())
        {
            return {};
        }

        const auto other = fields_for(session, *node, section);
        std::erase_if(fields,
                      [&](const auto& value)
                      {
                          return std::ranges::find(other, value.name, &field::name) == other.end();
                      });
        for (auto& value : fields)
        {
            const auto matching = std::ranges::find(other, value.name, &field::name);
            value.mixed |= value.value != matching->value;
        }
    }

    return fields;
}
} // namespace designer_inspector

/// @brief Bind a draft to the current primary selection and revision.
void designer_authoring::begin_field(const document_session& session, std::string_view name,
                                     std::string& status)
{
    if (const auto property = bindable(name);
        property && bound(designer_inspector::selected_element(session), *property))
    {
        return;
    }

    const auto fields = designer_inspector::common_fields(session, section_, selected_ids_);
    if (const auto found = std::ranges::find(fields, name, &designer_inspector::field::name);
        found != fields.end())
    {
        if (!admit_field(draft_.begin(found->mixed ? "" : found->value), status))
        {
            return;
        }

        editing_ = name;
        edit_target_ = session.selected();
        edit_revision_ = session.revision_id();
        draft_.select_all();
    }
}

/// @brief Apply validated input as one transaction across selected elements.
void designer_authoring::commit_field(document_session& session, std::string& status)
{
    if (session.selected() != edit_target_ || session.revision_id() != edit_revision_)
    {
        status = "Selection changed while editing";
        return;
    }

    if (editing_ == "preview-value")
    {
        commit_preview_value(session, status);
        return;
    }

    const auto fields = designer_inspector::common_fields(session, section_, selected_ids_);
    const auto found = std::ranges::find(fields, editing_, &designer_inspector::field::name);
    if (found == fields.end() || (!found->mixed && found->value == draft_.value()))
    {
        return;
    }

    const auto parsed = found->parse(draft_.value());
    if (const auto* error = std::get_if<std::string_view>(&parsed))
    {
        status = *error;
        return;
    }

    auto ids = selected_ids_;
    ids.push_back(edit_target_);
    const auto saved = session.edit_elements(ids, std::get<designer_inspector::field_edit>(parsed));
    status = saved ? "" : "Value rejected by the current layout";
}
} // namespace atlas::editor
