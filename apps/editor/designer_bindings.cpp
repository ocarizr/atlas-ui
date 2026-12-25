/** @file @brief Designer controls for scalar ViewModel property bindings. */
#include "designer_authoring.hpp"
#include "editor_text_field.hpp"
#include "flow_values.hpp"
#include <algorithm>

namespace atlas::editor
{
namespace
{
/// @brief Interactive row color.
constexpr std::array<float, 4> background{0.14F, 0.21F, 0.30F, 1};
/// @brief Transparent text row color.
constexpr std::array<float, 4> clear{0, 0, 0, 0};
} // namespace

/// @brief Only properties with scalar runtime adapters offer authored property bindings.
std::optional<ui::property> designer_authoring::bindable(std::string_view field_name)
{
    if (field_name == "Width")
    {
        return ui::property::width;
    }

    if (field_name == "Height")
    {
        return ui::property::height;
    }

    if (field_name == "Opacity")
    {
        return ui::property::opacity;
    }

    if (field_name == "Visible")
    {
        return ui::property::visible;
    }

    if (field_name == "Caption")
    {
        return ui::property::text;
    }

    return {};
}

/// @brief Find a declaration without traversing dots inside member names.
const ui_content::property_binding* designer_authoring::bound(const ui_content::element& node,
                                                              ui::property property)
{
    const auto found = std::ranges::find_if(node.properties,
                                            [property](const auto& value)
                                            {
                                                return value.binding.target == property;
                                            });
    return found == node.properties.end() ? nullptr : &*found;
}

/// @brief Build source navigation without changing the selected element.
void designer_authoring::append_binding_picker(panel_plan& plan, ui::layout_rect bounds,
                                               const document_session& session)
{
    auto y = bounds.y;
    const auto bottom = bounds.y + bounds.height;
    const auto emit =
        [&](std::string label, std::string target = {}, control_kind kind = control_kind::designer)
    {
        if (y + 23.F <= bottom)
        {
            plan.controls.push_back(
                {{bounds.x, y, bounds.width, 23},
                 target.empty() ? clear : background,
                 std::move(label),
                 {target.empty() ? control_kind::none : kind, std::move(target)}});
            y += 25.F;
        }
    };

    const auto property = *binding_property_;
    const auto& node = *std::ranges::find(session.document().elements, session.selected(),
                                          &ui_content::element::id);
    emit("Property Inspector", "bind-close");
    if (const auto* route = bound(node, property))
    {
        emit("Source | " + route->model + "." + route->binding.source);
        if (binding_preview_)
        {
            emit("Preview only");
            emit(session.property_binding_value(*route));
            emit(editing_ == "preview-value" ? editor_field_caption(draft_) : "Edit test value",
                 "bind-edit-value");
            emit("Reset to schema default", "bind-reset-value");
            emit("Back to binding", "bind-preview");
            return;
        }

        emit(session.property_binding_value(*route), "bind-preview");
        if (const auto context = std::ranges::find(session.document().models, route->model,
                                                   &ui_content::model_context::name);
            context != session.document().models.end())
        {
            emit("Open definition", "definition:" + assets::format_id(context->source.id),
                 control_kind::view_model);
        }

        emit("Remove binding", "bind-remove");
        if (route->binding.mode == ui_mvvm::binding_mode::two_way)
        {
            emit("Existing route | Two-way");
        }
    }

    if (binding_context_.empty())
    {
        emit("Attach ViewModel", "dock-open", control_kind::view_model);
    }
    else
    {
        emit("Context | " + binding_context_, "bind-context:");
    }

    emit("Direction | ViewModel to UI");
    std::vector<std::string> choices;
    if (binding_context_.empty())
    {
        for (const auto& context : session.document().models)
        {
            choices.push_back(context.name);
        }
    }
    else
    {
        choices = session.compatible_fields(binding_context_, property);
        if (choices.empty())
        {
            emit("No compatible Fields");
        }
    }

    const auto capacity = static_cast<std::size_t>(std::max(0.F, (bottom - y) / 25.F));
    if (capacity == 0)
    {
        return;
    }

    const auto page_size = choices.size() > capacity && capacity > 1 ? capacity - 1 : capacity;
    const auto pages = std::max(std::size_t{1}, (choices.size() + page_size - 1) / page_size);
    binding_page_ %= pages;
    const auto first = binding_page_ * page_size;
    for (auto index = first; index < std::min(choices.size(), first + page_size); ++index)
    {
        emit(choices[index],
             (binding_context_.empty() ? "bind-context:" : "bind-field:") + choices[index]);
    }

    if (pages > 1)
    {
        emit("More sources", "bind-next");
    }
}

/// @brief Apply one picker command to the current document.
bool designer_authoring::binding_command(std::string_view target, document_session& session,
                                         std::string& status)
{
    if (target.starts_with("bind:"))
    {
        binding_property_ = bindable(target.substr(5));
        binding_preview_ = false;
        binding_context_.clear();
        editing_.clear();
        binding_page_ = 0;
        return true;
    }

    if (!binding_property_ || !target.starts_with("bind-"))
    {
        return false;
    }

    if (target == "bind-close")
    {
        binding_property_.reset();
        editing_.clear();
    }
    else if (target == "bind-preview" || target == "bind-edit-value" ||
             target == "bind-reset-value")
    {
        const auto& node = *std::ranges::find(session.document().elements, session.selected(),
                                              &ui_content::element::id);
        if (const auto* route = bound(node, *binding_property_))
        {
            if (target == "bind-preview")
            {
                binding_preview_ = !binding_preview_;
                editing_.clear();
            }
            else if (target == "bind-reset-value")
            {
                if (!session.reset_preview_value(route->model, route->binding.source))
                {
                    status = "Cannot reset preview";
                    return true;
                }

                editing_.clear();
                status.clear();
            }
            else
            {
                const auto current = session.preview_value(*route);
                if (!current)
                {
                    status = "Preview value unavailable";
                    return true;
                }

                if (!admit_field(draft_.begin(flow_value(*current)), status))
                {
                    return true;
                }

                draft_.select_all();
                editing_ = "preview-value";
                edit_target_ = session.selected();
                edit_revision_ = session.revision_id();
            }
        }
    }
    else if (target == "bind-next")
    {
        ++binding_page_;
    }
    else if (target == "bind-remove")
    {
        if (session.remove_property_binding(*binding_property_))
        {
            binding_property_.reset();
        }
    }
    else if (target.starts_with("bind-context:"))
    {
        binding_context_ = target.substr(13);
        binding_page_ = 0;
    }
    else if (target.starts_with("bind-field:"))
    {
        if (session.set_property_binding(*binding_property_, binding_context_, target.substr(11)))
        {
            binding_property_.reset();
        }
        else
        {
            status = "The Field is unavailable or incompatible with the property";
        }
    }

    return true;
}

/// @brief Apply one test value using the current Field's exact type.
void designer_authoring::commit_preview_value(document_session& session, std::string& status)
{
    if (!binding_property_)
    {
        return;
    }

    const auto& node = *std::ranges::find(session.document().elements, session.selected(),
                                          &ui_content::element::id);
    if (const auto* route = bound(node, *binding_property_))
    {
        const auto current = session.preview_value(*route);
        const auto value = current ? parse_flow_value(*current, draft_.value()) : std::nullopt;
        if (!value || !session.set_preview_value(route->model, route->binding.source, *value))
        {
            status = "Invalid preview value";
            return;
        }

        status = "Preview value updated";
    }
}
} // namespace atlas::editor
