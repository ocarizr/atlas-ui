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
    using source_key = std::pair<std::string, std::string>; ///< Named immutable collection route.
    std::map<source_key, const mvvm::collection_view*> overrides;
    std::set<source_key> used;
    if (options.immutable_collections.size() > options.generation.max_hosts)
    {
        throw std::invalid_argument("immutable collection override limit exceeded");
    }

    for (const auto& value : options.immutable_collections)
    {
        if (!value.value || value.model.empty() || value.model.size() > 64 ||
            value.collection.empty() || value.collection.size() > 64 ||
            !overrides.emplace(source_key{value.model, value.collection}, value.value).second)
        {
            throw std::invalid_argument("invalid or duplicate immutable collection override");
        }
    }

    for (const auto& host : source.elements)
    {
        if (host.widget)
        {
            auto compiled = compiler.compile_placement(host, *host.widget);
            const auto id =
                session.mount_widget(authored.at(host.id), generation_factory(compiled));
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
        const source_key key{host.generation->model, host.generation->collection};
        const auto immutable = overrides.find(key);
        if (immutable != overrides.end())
        {
            for (const auto& node : compiled->value.elements)
            {
                if (std::ranges::any_of(node.item_properties,
                                        [](const auto& binding)
                                        {
                                            return !binding.presence &&
                                                   binding.binding.mode ==
                                                       ui_mvvm::binding_mode::two_way;
                                        }))
                {
                    throw std::invalid_argument(
                        "immutable item source cannot have two-way bindings");
                }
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
        configure_viewport(host, source, authored.at(host.id), id, options);
        retain_host(host.id, id, std::move(compiled));
    }

    dependencies = std::move(compiler.dependencies);
    dependencies.insert(compiler.materials.dependencies.begin(),
                        compiler.materials.dependencies.end());
    shaders = std::move(compiler.materials.shaders);
    if (used.size() != overrides.size())
    {
        throw std::invalid_argument("unknown immutable collection override route");
    }

    session.synchronize(options.reads.cancellation);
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
void generation_runtime::configure_viewport(const element& host, const document& source,
                                            ui::element_handle target, std::size_t id,
                                            const construction& options)
{
    if (!host.generation || !host.generation->policy.virtualization)
    {
        return;
    }

    if (std::ranges::any_of(options.navigation,
                            [&host](const auto& route)
                            {
                                return route.element == host.id;
                            }))
    {
        throw std::invalid_argument("virtual viewport cannot own a Flow control route");
    }

    viewports_.emplace_back(target, id);
    if (source.focus_input)
    {
        const auto& actions = source.focus_input->actions;
        session.configure_navigation(id, {actions.up, actions.down, {}, {}});
    }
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
        session.set_viewport(host, {.height = scroll ? scroll->viewport.height : 0});
    }

    const auto before = session.revision();
    session.synchronize();
    return before != session.revision();
}

/// @brief Resolve only an authored generation host in this instance.
std::size_t generation_runtime::host(std::string_view id) const
{
    return hosts_.at(std::string{id});
}

/// @brief Current full tickets resolve to one retained local context, never a recycled predecessor.
std::shared_ptr<local_entry> generation_runtime::local(const entry_ticket& ticket) const
{
    if (!session.accepts(ticket))
    {
        throw std::invalid_argument("stale generated entry context");
    }

    for (const auto& weak : control_->locals)
    {
        if (auto value = weak.lock(); value && value->ticket == ticket)
        {
            return value;
        }
    }

    throw std::invalid_argument("generated entry has no compiled local context");
}

/// @brief Stable creation order includes pending input cleanup owners until their resources retire.
void generation_runtime::begin(std::uint64_t frame)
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
                state->models.at(spec.name)->begin_frame(frame);
            }
        }
    }
}

/// @brief Field observers request later generated publication, preserving the ordinary input
/// boundary.
void generation_runtime::flush()
{
    for (const auto& weak : control_->locals)
    {
        if (const auto state = weak.lock())
        {
            for (const auto& spec : state->compiled->models)
            {
                state->models.at(spec.name)->flush();
            }
        }
    }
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
