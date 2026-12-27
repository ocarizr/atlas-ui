/** @file @brief Connect compiled widget factories to authored collection hosts and local model
 * phases. */
#include "generation_compiler.hpp"
#include <algorithm>
#include <atlas/ui_content/flow.hpp>

namespace atlas::ui_content::detail
{
namespace
{
/// @brief Retain the compiled template through both bounded factory phases.
entry_factory generation_factory(const std::shared_ptr<compiled_entry>& compiled)
{
    return {.create =
                [compiled](entry_context& context)
            {
                compiled->create(context);
            },
            .refresh =
                [compiled](entry_context& context)
            {
                compiled->refresh(context);
            }};
}

using source_key = std::pair<std::string, std::string>; ///< Named immutable collection route.
using captures = std::map<source_key, const mvvm::collection_view*>; ///< Immutable overrides.

/// @brief Require distinct well-formed model and collection names within the host budget.
bool index_captures(const construction& options, captures& overrides)
{
    if (options.immutable_collections.size() > options.generation.max_hosts)
    {
        return false;
    }

    for (const auto& value : options.immutable_collections)
    {
        if (!value.value || value.model.empty() || value.model.size() > 64 ||
            value.collection.empty() || value.collection.size() > 64 ||
            !overrides.emplace(source_key{value.model, value.collection}, value.value).second)
        {
            return false;
        }
    }

    return true;
}

/// @brief A captured source cannot accept reverse writes.
bool accepts_capture(const compiled_entry& compiled)
{
    for (const auto& node : compiled.value.elements)
    {
        if (std::ranges::any_of(node.item_properties,
                                [](const auto& binding)
                                {
                                    return !binding.presence &&
                                           binding.binding.mode == ui_mvvm::binding_mode::two_way;
                                }))
        {
            return false;
        }
    }

    return true;
}
} // namespace

/// @brief Resolve all templates once and realize the initial bounded publication privately.
generation_runtime::generation_runtime(ui::element_tree& tree, ui::input_session& input,
                                       const document& source, const elements& authored,
                                       const construction& options, const model_map& models,
                                       std::shared_ptr<scripting::domain> domain)
    : session(tree, input, options.generation, options.memory, options.diagnostics)
{
    auto memory = options.memory
                      ? options.memory
                      : std::shared_ptr<std::pmr::memory_resource>{std::pmr::new_delete_resource(),
                                                                   [](std::pmr::memory_resource*)
                                                                   {
                                                                   }};
    control_ = std::make_shared<generation_control>(memory, std::move(domain), options.generation,
                                                    options.diagnostics);
    control_->session = &session;
    generation_compiler compiler{source, options, models, control_};
    captures overrides;
    std::set<source_key> used;
    if (!index_captures(options, overrides))
    {
        return;
    }

    for (const auto& host : source.elements)
    {
        if (host.widget)
        {
            auto compiled = compiler.compile_placement(host, *host.widget);
            if (!compiled)
            {
                return;
            }

            const auto id =
                session.mount_widget(authored.at(host.id), generation_factory(compiled));
            if (id == generation_session::invalid_host)
            {
                return;
            }

            retain_host(host.id, id, std::move(compiled));
            continue;
        }

        if (!host.generation)
        {
            continue;
        }

        const auto& model = models.at(host.generation->model);
        const auto collection = model->description().collection(host.generation->collection);
        auto compiled = compiler.compile(host, *host.generation, model->description(), collection);
        if (!compiled)
        {
            return;
        }

        const source_key key{host.generation->model, host.generation->collection};
        const auto immutable = overrides.find(key);
        if (immutable != overrides.end())
        {
            if (!accepts_capture(*compiled))
            {
                return;
            }

            used.insert(key);
        }
        else
        {
            compiled->source_model = model;
        }

        const auto factory = generation_factory(compiled);
        const auto id = immutable == overrides.end()
                            ? session.add(authored.at(host.id), model, collection, factory,
                                          host.generation->policy)
                            : session.add(authored.at(host.id), model->description(), collection,
                                          *immutable->second, factory, host.generation->policy);
        if (id == generation_session::invalid_host)
        {
            return;
        }

        if (!configure_viewport(host, source, authored.at(host.id), id, options))
        {
            return;
        }

        retain_host(host.id, id, std::move(compiled));
    }

    dependencies = std::move(compiler.dependencies);
    dependencies.insert(compiler.materials.dependencies.begin(),
                        compiler.materials.dependencies.end());
    shaders = std::move(compiler.materials.shaders);
    if (used.size() != overrides.size())
    {
        return;
    }

    ready_ = session.synchronize(options.reads.cancellation);
}

/// @brief Retain scoped event routes and factory state for either kind of widget host.
void generation_runtime::retain_host(std::string_view id, std::size_t host,
                                     std::shared_ptr<compiled_entry> compiled)
{
    compiled->host = host;
    hosts_.emplace(id, host);
    for (const auto& node : compiled->value.elements)
    {
        events.insert(events.end(), node.events.begin(), node.events.end());
    }

    templates_.push_back(std::move(compiled));
}

/// @brief The generated viewport owns navigation while ordinary widgets own their control routes.
bool generation_runtime::configure_viewport(const element& host, const document& source,
                                            ui::element_handle target, std::size_t id,
                                            const construction& options)
{
    if (!host.generation || !host.generation->policy.virtualization)
    {
        return true;
    }

    if (std::ranges::any_of(options.navigation,
                            [&host](const auto& route)
                            {
                                return route.element == host.id;
                            }))
    {
        return false;
    }

    viewports_.emplace_back(target, id);
    if (source.focus_input)
    {
        const auto& actions = source.focus_input->actions;
        if (!session.configure_navigation(id, {actions.up, actions.down, {}, {}}))
        {
            return false;
        }
    }

    return true;
}

/// @brief Local model observers become inert before the borrowed session can be destroyed.
generation_runtime::~generation_runtime()
{
    control_->active = false;
}

/// @brief Allow live entry subscriptions to start playback after candidate publication.
void generation_runtime::bind_animation_player(instance& owner)
{
    control_->play_animation = [&owner](const entry_ticket& entry, std::string_view animation)
    {
        (void)owner.start_named_animation(entry, animation);
    };
}

/// @brief Measured height admission shares the ordinary all-host safe publication boundary.
bool generation_runtime::measure(const ui::layout_snapshot& geometry)
{
    for (const auto& [target, host] : viewports_)
    {
        const auto scroll = geometry.find_scroll(target);
        if (!session.set_viewport(host, {.height = scroll ? scroll->viewport.height : 0}))
        {
            return false;
        }
    }

    const auto before = session.revision();
    return session.synchronize() && before != session.revision();
}

/// @brief Resolve only an authored generation host in this instance.
std::optional<std::size_t> generation_runtime::try_host(std::string_view id) const
{
    auto found = hosts_.find(std::string{id});
    if (found == hosts_.end())
    {
        return {};
    }

    return found->second;
}

/// @brief Current full tickets resolve to one retained local context, never a recycled predecessor.
std::shared_ptr<local_entry> generation_runtime::local(const entry_ticket& ticket) const
{
    if (!session.accepts(ticket))
    {
        return {};
    }

    for (const auto& weak : control_->locals)
    {
        if (auto value = weak.lock(); value && value->ticket == ticket)
        {
            return value;
        }
    }

    return {};
}

/// @brief Stable creation order includes pending input cleanup owners until their resources retire.
bool generation_runtime::begin(std::uint64_t frame)
{
    control_->frame = frame;
    std::erase_if(control_->locals,
                  [](const auto& state)
                  {
                      return state.expired();
                  });
    for (const auto& weak : control_->locals)
    {
        if (const auto state = weak.lock())
        {
            for (const auto& spec : state->compiled->models)
            {
                if (!state->models.at(spec.name)->try_begin_frame(frame).has_value())
                {
                    return false;
                }
            }
        }
    }

    return true;
}

/// @brief Field observers request later generated publication, preserving the ordinary input
/// boundary.
bool generation_runtime::flush()
{
    for (const auto& weak : control_->locals)
    {
        if (const auto state = weak.lock())
        {
            for (const auto& spec : state->compiled->models)
            {
                if (!state->models.at(spec.name)->try_flush().has_value())
                {
                    return false;
                }
            }
        }
    }

    return true;
}

/// @brief Palette replacement preserves per-entry model/control state through the same transaction.
void generation_runtime::invalidate()
{
    for (const auto& [name, host] : hosts_)
    {
        (void)name;
        session.invalidate(host);
    }
}
} // namespace atlas::ui_content::detail
