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
        throw std::invalid_argument("UI instance has no generated hosts");
    }

    return impl_->generated->local(entry)->compiled->value.elements;
}

/// @brief Material-owned and direct textures use the same compiled entry-local lookup.
std::optional<assets::asset_ref> instance::texture(const entry_ticket& entry,
                                                   std::string_view id) const
{
    (void)find(entry, id);
    const auto state = impl_->generated->local(entry);
    const auto& elements = state->compiled->value.elements;
    const auto found = std::ranges::find(elements, id, &element::id);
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

    try
    {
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
    catch (const std::out_of_range&)
    {
        return false;
    }
    catch (const std::invalid_argument&)
    {
        return false;
    }
}

/// @brief Cache native host IDs during composition rather than resolving authored strings per item.
std::size_t instance::generation_host(std::string_view id) const
{
    if (!impl_->generated)
    {
        throw std::invalid_argument("UI instance has no generated hosts");
    }

    return impl_->generated->host(id);
}

/// @brief Borrow the session for native selection, immutable capture handling and completion
/// validation.
generation_session& instance::generated()
{
    if (!impl_->generated)
    {
        throw std::invalid_argument("UI instance has no generated hosts");
    }

    return impl_->generated->session;
}

/// @brief Template-local IDs resolve only through a currently published full entry ticket.
ui::element_handle instance::find(const entry_ticket& entry, std::string_view id) const
{
    if (!impl_->generated)
    {
        throw std::invalid_argument("UI instance has no generated hosts");
    }

    return impl_->generated->session.find(entry, id);
}

/// @brief Structural realization occurs after input end and prior command application, before
/// capture.
void instance::synchronize_generated(const std::stop_token& cancellation)
{
    if (impl_->generated)
    {
        impl_->generated->session.synchronize(cancellation);
        impl_->retire_detached_animations();
    }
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
mvvm::view_model& instance::model(const entry_ticket& entry, std::string_view context)
{
    if (!impl_->generated)
    {
        throw std::invalid_argument("UI instance has no generated hosts");
    }

    return *impl_->generated->local(entry)->models.at(std::string{context});
}

/// @brief Entry and descendant generations are validated before any model command can be admitted.
void instance::write_back(const entry_ticket& entry, std::string_view id, ui::property property,
                          ui::property_value value)
{
    (void)find(entry, id);
    const auto state = impl_->generated->local(entry);
    if (!entry.item)
    {
        throw std::invalid_argument("absent entries cannot accept reverse writes");
    }

    for (const auto& binding : state->compiled->properties)
    {
        if (binding.node == id && binding.target == property)
        {
            if (!binding.binding)
            {
                throw std::invalid_argument("presence binding is read-only");
            }

            if (!state->compiled->source_model)
            {
                throw std::invalid_argument("immutable item source is read-only");
            }

            binding.binding->write_back(*state->compiled->source_model, *entry.item,
                                        std::move(value));
            return;
        }
    }

    for (const auto& binding : state->properties)
    {
        if (binding.node == id && binding.target == property &&
            binding.mode == ui_mvvm::binding_mode::two_way)
        {
            binding.model->set(
                binding.field,
                ui_mvvm::convert_value(std::move(value),
                                       binding.model->description().type(binding.field), property));
            return;
        }
    }

    throw std::invalid_argument("entry property is not a live two-way binding");
}
} // namespace atlas::ui_content
