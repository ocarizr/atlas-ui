/** @file @brief Per-entry model isolation, weak dirty subscriptions and scoped script cleanup. */
#include "generation_runtime.hpp"
#include <algorithm>
#include <set>

namespace atlas::ui_content::detail
{
namespace
{
/// @brief Scalar notifications only request a later owner publication; they never touch UI state.
class local_dirty_observer final : public mvvm::observer
{
  public:
    local_dirty_observer(std::weak_ptr<generation_control> control, std::size_t host)
        : control_(std::move(control)), host_(host)
    {
    } ///< Borrow the realization owner weakly.

    bool on_notify(const mvvm::notification&, mvvm::view_model&) override
    {
        if (const auto state = control_.lock(); state && state->active)
        {
            state->session->invalidate(host_);
        }

        return true;
    } ///< Preserve the model dispatch boundary and source/UI ownership separation.
  private:
    std::weak_ptr<generation_control> control_; ///< Inert after the owning composition retires.
    std::size_t host_;                          ///< Source host whose entry scalar values changed.
};

/// @brief Scope a model action's playback request to one published placement.
class local_animation_trigger final : public mvvm::observer
{
  public:
    /// @brief Retain the local clip ID and borrow the publication owner weakly.
    local_animation_trigger(std::weak_ptr<generation_control> control, entry_ticket entry,
                            std::string clip)
        : control_(std::move(control)), entry_(entry), clip_(std::move(clip))
    {
    }

    /// @brief Ignore deferred notifications once their source placement has retired.
    bool on_notify(const mvvm::notification&, mvvm::view_model&) override
    {
        if (const auto control = control_.lock(); control && control->active &&
                                                  control->session->accepts(entry_) &&
                                                  control->play_animation)
        {
            control->play_animation(entry_, clip_);
        }

        return true;
    }

  private:
    std::weak_ptr<generation_control> control_; ///< Inert after the realization owner retires.
    entry_ticket entry_; ///< Full placement generation, never just a physical handle.
    std::string clip_;   ///< Widget-local authored playback ID.
};
} // namespace

/// @brief Reserve bounded weak state independently of collection size and source retention.
generation_control::generation_control(std::shared_ptr<std::pmr::memory_resource> resource,
                                       std::shared_ptr<scripting::domain> scripts,
                                       generation_limits policy, diagnostics::services sinks)
    : memory(std::move(resource)), domain(std::move(scripts)), limits(policy),
      diagnostics(std::move(sinks)), locals(0, memory.get())
{
    locals.reserve(limits.max_cells * 2);
}

/// @brief Candidate model columns and pending-retirement models share one admission bound.
generation_model_lease::generation_model_lease(std::shared_ptr<generation_control> state,
                                               std::size_t models)
    : control(std::move(state)), count(models)
{
    if (count > control->limits.max_local_models - control->models)
    {
        count = 0;
        return;
    }

    control->models += count;
}

/// @brief Constructor failure and ordinary retirement release the same reservation.
generation_model_lease::~generation_model_lease()
{
    control->models -= count;
}

/// @brief Compile field handles once against fresh entry-local model instances.
local_entry::local_entry(std::shared_ptr<compiled_entry> source, entry_ticket binding)
    : compiled(std::move(source)), reservation(compiled->control, compiled->models.size()),
      ticket(binding)
{
    if (reservation.count != compiled->models.size())
    {
        return;
    }

    const auto& control = *compiled->control;
    for (const auto& spec : compiled->models)
    {
        std::shared_ptr<mvvm::view_model> model =
            spec.factory ? spec.factory({}, control.memory, control.diagnostics)
                         : std::make_unique<mvvm::view_model>(spec.schema, mvvm::runtime_limits{},
                                                              control.memory, control.diagnostics);
        if (!model || model->inspect().frame || model->inspect().failed)
        {
            return;
        }

        if (control.frame)
        {
            if (!model->try_begin_frame(control.frame).has_value())
            {
                return;
            }
        }

        models.emplace(spec.name, std::move(model));
    }

    auto observer = std::make_shared<local_dirty_observer>(compiled->control, compiled->host);
    std::set<std::pair<std::string, std::uint32_t>> observed;
    for (const auto& node : compiled->value.elements)
    {
        for (const auto& property : node.properties)
        {
            const auto model = models.at(property.model);
            const auto field = model->description().field(property.binding.source);
            const auto value = model->read(field);
            if (!value || !ui_mvvm::convert_property(*value, property.binding.target))
            {
                return;
            }

            if (observed.emplace(property.model, field.index).second)
            {
                subscriptions.emplace_back(model, model->subscribe(field, observer));
                if (!subscriptions.back().second.sequence)
                {
                    subscriptions.pop_back();
                    return;
                }
            }

            properties.push_back(
                {node.id, model, field, property.binding.target, property.binding.mode});
        }
    }

    for (const auto& clip : compiled->value.animations)
    {
        if (clip.trigger_model.empty())
        {
            continue;
        }

        const auto model = models.at(clip.trigger_model);
        const auto action = model->description().action(clip.trigger_action);
        if (compiled->animate)
        {
            auto trigger =
                std::make_shared<local_animation_trigger>(compiled->control, ticket, clip.id);
            subscriptions.emplace_back(model, model->subscribe(action, std::move(trigger)));
            if (!subscriptions.back().second.sequence)
            {
                subscriptions.pop_back();
                return;
            }
        }
    }

    ready = true;
}

/// @brief Input cleanup retains this state until every handler has completed disable/end.
local_entry::~local_entry()
{
    for (const auto& [model, subscription] : subscriptions)
    {
        model->unsubscribe(subscription);
    }

    for (const auto& [name, context] : script_contexts)
    {
        (void)name;
        compiled->control->domain->release_context(context);
    }
}
} // namespace atlas::ui_content::detail
