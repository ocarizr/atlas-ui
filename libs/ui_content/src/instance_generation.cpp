/** @file @brief Scoped entry lookup, explicit reverse demands and generated publication boundaries.
 */
#include "instance_state.hpp"

namespace atlas::ui_content
{
/// @brief Consumers recalculate layout once after a changed measured virtualization window.
bool instance::measure_generated(const ui::layout_snapshot& geometry)
{
    return impl_->generated && impl_->generated->measure(geometry);
}

/// @brief Consumers invalidate cached paint when an item update publishes without layout changes.
std::uint64_t instance::generated_revision() const
{
    return impl_->generated ? impl_->generated->session.revision() : 0;
}

/// @brief Hosts enumerate static template metadata without manufacturing authored IDs per cell.
std::span<const element> instance::entry_elements(const entry_ticket& entry) const
{
    if (!impl_->generated)
    {
        return {};
    }

    const auto state = impl_->generated->local(entry);
    if (!state)
    {
        return {};
    }

    return state->compiled->value.elements;
}

/// @brief Material-owned and direct textures use the same compiled entry-local lookup.
std::optional<assets::asset_ref> instance::texture(const entry_ticket& entry,
                                                   std::string_view id) const
{
    if (!impl_->tree.contains(find(entry, id)))
    {
        return {};
    }

    const auto state = impl_->generated->local(entry);
    if (!state)
    {
        return {};
    }

    const auto& elements = state->compiled->value.elements;
    const auto found = std::ranges::find(elements, id, &element::id);
    if (found == elements.end())
    {
        return {};
    }

    return state->compiled->textures.at(static_cast<std::size_t>(found - elements.begin()));
}

/// @brief Freshness and application must remain one non-reentrant operation on the UI owner.
bool instance::accepts_texture(const entry_ticket& entry, std::string_view id,
                               streaming::read_stamp stamp,
                               const streaming::catalog_streamer& active) const
{
    if (!impl_->generated || !impl_->generated->session.accepts(entry))
    {
        return false;
    }

    const auto reference = texture(entry, id);
    if (!reference || *reference != stamp.reference || !active.accepts(stamp))
    {
        return false;
    }

    const auto found = impl_->generated->dependencies.find(*reference);
    return found != impl_->generated->dependencies.end() &&
           found->second.revision == stamp.revision &&
           found->second.mount_generation == stamp.mount_generation;
}

/// @brief No session exists for ordinary static views.
generation_session* instance::try_generated() noexcept
{
    return impl_->generated ? &impl_->generated->session : nullptr;
}

/// @brief Resolve a host without creating one for an unknown authored name.
std::optional<std::size_t> instance::try_generation_host(std::string_view id) const
{
    return impl_->generated ? impl_->generated->try_host(id) : std::nullopt;
}

/// @brief Template-local IDs resolve only through a currently published full entry ticket.
ui::element_handle instance::find(const entry_ticket& entry, std::string_view id) const
{
    if (!impl_->generated)
    {
        return {};
    }

    return impl_->generated->session.find(entry, id);
}

/// @brief Structural realization occurs after input end and prior command application, before
/// capture.
bool instance::synchronize_generated(const std::stop_token& cancellation)
{
    if (impl_->generated)
    {
        if (!impl_->generated->session.synchronize(cancellation))
        {
            return false;
        }

        impl_->retire_detached_animations();
    }

    return true;
}

/// @brief Focus fallback is applied only after the new entry geometry has been captured.
void instance::restore_generated_focus()
{
    if (impl_->generated)
    {
        impl_->generated->session.restore_focus();
    }
}

/// @brief Borrow local state only while the full entry association remains current.
mvvm::view_model* instance::try_model(const entry_ticket& entry, std::string_view context)
{
    if (!impl_->generated)
    {
        return {};
    }

    const auto state = impl_->generated->local(entry);
    if (!state)
    {
        return nullptr;
    }

    const auto it = state->models.find(context);
    return it == state->models.end() ? nullptr : it->second.get();
}

/// @brief Entry and descendant generations are validated before any model command can be admitted.
bool instance::write_back(const entry_ticket& entry, std::string_view id, ui::property property,
                          ui::property_value value)
{
    if (!impl_->tree.contains(find(entry, id)))
    {
        return {};
    }

    const auto state = impl_->generated->local(entry);
    if (!state || !entry.item)
    {
        return {};
    }

    for (const auto& binding : state->compiled->properties)
    {
        if (binding.node == id && binding.target == property)
        {
            if (!binding.binding)
            {
                return {};
            }

            if (!state->compiled->source_model)
            {
                return {};
            }

            return binding.binding->write_back(*state->compiled->source_model, *entry.item,
                                               std::move(value));
        }
    }

    for (const auto& binding : state->properties)
    {
        if (binding.node == id && binding.target == property &&
            binding.mode == ui_mvvm::binding_mode::two_way)
        {
            const auto type = binding.model->description().type(binding.field);
            if (!type)
            {
                return false;
            }

            auto converted = ui_mvvm::convert_value(std::move(value), *type, property);
            return converted && binding.model->set(binding.field, std::move(*converted));
        }
    }

    return false;
}
} // namespace atlas::ui_content
