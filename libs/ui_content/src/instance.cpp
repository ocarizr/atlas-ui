/** @file @brief Authored UI owner access and explicit model/behavior frame coordination. */
#include "instance_state.hpp"
#include <atlas/diagnostics/services.hpp>

namespace atlas::ui_content
{
/// @brief A completed candidate is the sole owner of its composed UI.
instance::instance(std::unique_ptr<impl> state) : impl_{std::move(state)}
{
}

/// @brief Member order releases handlers before scripts, subscriptions, and tree.
instance::~instance()
{
    for (const auto& [model, route] : impl_->animation_routes)
    {
        model->unsubscribe(route);
    }
}

/// @brief Retain the exact XML/prepared declarations without exposing live Lua registrations.
std::span<const event_action> instance::event_bindings() const
{
    return impl_->events;
}

/// @brief An authored ID never resolves to a different element after the original is removed.
ui::element_handle instance::find(std::string_view id) const
{
    const auto found = impl_->elements.find(id);
    if (found == impl_->elements.end() || !impl_->tree.contains(found->second))
    {
        return {};
    }

    return found->second;
}

/// @brief Supply a texture reference to the host's typed content and residency pipeline.
std::optional<assets::asset_ref> instance::texture(std::string_view id) const
{
    (void)find(id);
    const auto found = impl_->textures.find(id);
    return found == impl_->textures.end() ? std::nullopt : std::optional{found->second};
}

/// @brief A focus bookmark never retains live tree identity across reconstruction.
std::string instance::authored_id(ui::element_handle element) const
{
    for (const auto& [name, target] : impl_->elements)
    {
        if (target == element && impl_->tree.contains(target))
        {
            return name;
        }
    }

    return {};
}

/// @brief Borrow immutable HLSL and keys; native compilation belongs to the renderer owner.
std::span<const material_shader_source> instance::material_shaders() const
{
    return impl_->material_shaders;
}

/// @brief Reject a composition whose material dependency belongs to a superseded mount.
bool instance::materials_current(const streaming::catalog_streamer& storage) const noexcept
{
    return std::ranges::all_of(impl_->material_dependencies,
                               [&](const auto& dependency)
                               {
                                   return storage.accepts(dependency.second);
                               });
}

/// @brief Probe authored model names without assuming they are registered.
mvvm::view_model* instance::try_model(std::string_view context) noexcept
{
    const auto found = impl_->models.find(context);
    return found == impl_->models.end() ? nullptr : found->second.get();
}

/// @brief The host supplies viewport and layout execution to this private tree.
ui::element_tree& instance::tree()
{
    return impl_->tree;
}

/// @brief Input events enter on the owner through the existing input session.
ui::input_session& instance::input()
{
    return impl_->input;
}

/// @brief Native work and result delivery use the existing Lua domain owner interface.
scripting::domain& instance::scripts()
{
    return *impl_->domain;
}

/// @brief Models and the director enter the same frame before any scripted UI event.
bool instance::begin_models(std::uint64_t frame)
{
    if (frame <= 1)
    {
        return false;
    }

    for (const auto& context : impl_->model_order)
    {
        if (!impl_->models.at(context)->try_begin_frame(frame).has_value())
        {
            return false;
        }
    }

    if (impl_->generated)
    {
        if (!impl_->generated->begin(frame))
        {
            return false;
        }
    }

    return impl_->domain->try_begin_frame(frame).has_value();
}

/// @brief The coordinator controls when observer changes and property demands are published.
bool instance::synchronize()
{
    diagnostics::operation_measurement scope{impl_->diagnostics, {"ui.content.sync", "ui.content"}};
    impl_->synchronize_palette();
    for (const auto& context : impl_->model_order)
    {
        if (!impl_->models.at(context)->try_flush().has_value())
        {
            scope.fail();
            return false;
        }
    }

    if (impl_->generated)
    {
        if (!impl_->generated->flush())
        {
            scope.fail();
            return false;
        }
    }

    if (!impl_->domain->try_synchronize().has_value())
    {
        scope.fail();
        return false;
    }

    for (const auto& context : impl_->model_order)
    {
        if (const auto binding = impl_->bindings.find(context); binding != impl_->bindings.end())
        {
            if (binding->second->try_publish() != ui::command_capacity::available)
            {
                scope.fail();
                return false;
            }
        }
    }

    return true;
}

/// @brief Apply a host palette selection outside model/input dispatch without touching layout.
void instance::refresh_palette()
{
    impl_->synchronize_palette();
}

/// @brief Only an explicit reverse demand can update a two-way binding.
bool instance::write_back(std::string_view id, ui::property property, ui::property_value value)
{
    const auto target = find(id);
    if (!impl_->tree.contains(target))
    {
        return false;
    }

    const auto found = impl_->properties.find({target.index, property});
    if (found == impl_->properties.end())
    {
        return false;
    }

    return found->second.session->write_back(found->second.token, std::move(value));
}
} // namespace atlas::ui_content
