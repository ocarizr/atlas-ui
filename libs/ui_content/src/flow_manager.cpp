/** @file @brief Public owner-thread Flow Manager and deferred navigation commands. */
#include "flow_state.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>
#include <cmath>

namespace atlas::ui_content
{
namespace
{
/// @brief Keep external lifecycle callbacks from reentering a publication.
class sync_guard
{
  public:
    explicit sync_guard(bool& busy) : busy_{busy}
    {
        busy_ = true;
    } ///< Open a sync operation.

    ~sync_guard()
    {
        busy_ = false;
    } ///< Restore admission on scope exit.

    sync_guard(const sync_guard&) = delete;            ///< Never copy an active guard.
    sync_guard& operator=(const sync_guard&) = delete; ///< Never copy an active guard.
  private:
    bool& busy_; ///< Owner's reentrancy flag.
};
} // namespace

/// @brief Validate topology before admitting the first navigation command.
flow_manager::impl::impl(flow_document source, flow_loader factory, diagnostics::services sinks,
                         flow_guard_evaluator evaluator)
    : graph{std::move(source)}, guards{std::move(evaluator)}, loader{std::move(factory)},
      diagnostics{std::move(sinks)}, admission{std::make_shared<detail::flow_admission>()},
      current(graph.regions.size())
{
    if (!validate_flow(graph) || !loader)
    {
        failure = "Flow requires a valid graph and a screen loader";
        closed = true;
        return;
    }

    for (const auto& value : graph.regions)
    {
        if (value.owner.empty())
        {
            root = region(value.id);
        }
    }

    for (const auto& value : graph.parameters)
    {
        parameters.push_back(value.value);
    }
}

/// @brief Navigation is an owner service with a single publication at a time.
bool flow_manager::impl::check() const noexcept
{
    return admission->owner == std::this_thread::get_id() && !busy && !closed;
}

/// @brief Retain graph and load policy in one independent viewport owner.
flow_manager::flow_manager(flow_document graph, flow_loader loader, diagnostics::services sinks,
                           flow_guard_evaluator guards)
    : impl_{std::make_unique<impl>(std::move(graph), std::move(loader), std::move(sinks),
                                   std::move(guards))}
{
}

flow_manager::~flow_manager() = default; ///< Discard pending work and release owner views.

/// @brief Diagnostics copy only names, including inactive lightweight history bookmarks.
std::vector<std::pair<std::string, std::vector<std::string>>> flow_manager::history() const
{
    if (!impl_->check())
    {
        return {};
    }

    std::vector<std::pair<std::string, std::vector<std::string>>> result;
    for (std::size_t index = 0; index < impl_->current.size(); ++index)
    {
        std::vector<std::string> names;
        for (const auto& entry : impl_->current[index])
        {
            names.push_back(impl_->graph.screens[entry.screen].id);
        }

        result.emplace_back(impl_->graph.regions[index].id, std::move(names));
    }

    return result;
}

/// @brief Queue initialization for the next owner publication point.
bool flow_manager::start(std::string_view entry)
{
    if (!impl_->check())
    {
        return false;
    }

    if (!impl_->current.at(impl_->root).empty() || impl_->admission->command || impl_->candidate)
    {
        return false;
    }

    detail::flow_command command;
    if (!entry.empty())
    {
        command.entry = impl_->screen(entry);
        if (*command.entry >= impl_->graph.screens.size())
        {
            return false;
        }
    }

    impl_->admission->command = std::move(command);
    return true;
}

/// @brief Admit only one explicit action before the next sync point.
bool flow_manager::request(std::string_view transition)
{
    if (!impl_->check())
    {
        return false;
    }

    auto& admission = *impl_->admission;
    if (admission.busy || admission.command || transition.empty() || transition.size() > 64)
    {
        return false;
    }

    admission.command = detail::flow_command{std::string{transition}, 0};
    return true;
}

/// @brief Copy an exact host value while keeping authored parameter types immutable.
bool flow_manager::set_parameter(std::string_view name, mvvm::value value)
{
    if (!impl_->check())
    {
        return false;
    }

    const auto& parameters = impl_->graph.parameters;
    const auto found = std::ranges::find(parameters, name, &flow_parameter::id);
    if (found == parameters.end() || mvvm::type_of(found->value) != mvvm::type_of(value))
    {
        return false;
    }

    if (const auto* number = std::get_if<double>(&value); number && !std::isfinite(*number))
    {
        return false;
    }

    if (const auto* text = std::get_if<std::string>(&value))
    {
        if (text->size() > 4096 || mvvm::invalid_text_byte(*text))
        {
            return false;
        }
    }

    impl_->parameters.at(static_cast<std::size_t>(found - parameters.begin())) = std::move(value);
    return true;
}

/// @brief Cancel unpublished state and reopen the command slot.
bool flow_manager::cancel()
{
    if (!impl_->check())
    {
        return false;
    }

    impl_->clear_candidate();
    return true;
}

/// @brief Observe completion and publish at an explicit owner frame boundary.
flow_status flow_manager::advance(std::uint64_t frame)
{
    if (!impl_->check() || !impl_->check_frame(frame))
    {
        return flow_status::rejected;
    }

    const sync_guard sync{impl_->busy};
    impl_->frame = frame;
    if (!impl_->candidate && !impl_->admission->command)
    {
        return flow_status::idle;
    }

    diagnostics::operation_measurement scope{impl_->diagnostics, {"ui.flow.advance", "ui.content"}};
    impl_->failure = {};
    impl_->admission->busy = true;
    if (auto& command = impl_->admission->command; command)
    {
        auto next = std::move(*command);
        command.reset();
        if (!impl_->plan(next))
        {
            impl_->clear_candidate();
            scope.fail();
            return impl_->failure ? flow_status::failed : flow_status::rejected;
        }
    }

    const auto& candidate = impl_->candidate;
    if (candidate && candidate->edge && !impl_->enabled(*candidate->edge))
    {
        impl_->clear_candidate();
        scope.fail();
        return impl_->failure ? flow_status::failed : flow_status::rejected;
    }

    if (!impl_->poll())
    {
        if (impl_->failure)
        {
            impl_->clear_candidate();
            scope.fail();
            return flow_status::failed;
        }

        return flow_status::loading;
    }

    if (candidate && candidate->edge && !impl_->enabled(*candidate->edge))
    {
        impl_->clear_candidate();
        scope.fail();
        return impl_->failure ? flow_status::failed : flow_status::rejected;
    }

    impl_->publish(frame);
    impl_->clear_candidate();
    return flow_status::committed;
}

/// @brief Expose the last asynchronous load or cleanup error.
std::optional<std::string> flow_manager::failure() const
{
    if (impl_->admission->owner != std::this_thread::get_id())
    {
        return std::nullopt;
    }

    return impl_->failure;
}

/// @brief Borrow the published list in painter order.
std::vector<flow_presentation> flow_manager::presentation() const
{
    if (!impl_->check())
    {
        return {};
    }

    std::vector<flow_presentation> result;
    for (const auto& position : impl_->visible(impl_->current))
    {
        const auto& entry = impl_->current.at(position.region).at(position.index);
        if (entry.session)
        {
            const auto& region = impl_->graph.regions.at(position.region);
            instance* parent = nullptr;
            if (!region.owner.empty())
            {
                const auto owner =
                    impl_->region(impl_->graph.screens.at(impl_->screen(region.owner)).region);
                const auto& stack = impl_->current.at(owner);
                const auto found = std::ranges::find(stack, impl_->screen(region.owner),
                                                     &detail::flow_entry::screen);
                if (found != stack.end() && found->session)
                {
                    parent = found->session->view.get();
                }
            }

            result.push_back({region.id, impl_->graph.screens.at(entry.screen).id,
                              entry.session->view.get(), position.input, region.host, parent,
                              impl_->popup(entry)});
        }
    }

    return result;
}

namespace
{
/// @brief Resolve a focus bookmark only if it still participates in the current presentation.
bool restore(instance& view, const std::string& name)
{
    if (name.empty())
    {
        return false;
    }

    const auto target = view.find(name);
    if (!view.tree().contains(target) || !view.input().can_focus(target))
    {
        return false;
    }

    view.input().focus(target);
    return true;
}
} // namespace

/// @brief Restore a remembered authored focus ID or the menu's default when usable.
void flow_manager::restore_focus(instance& view)
{
    if (!impl_->check())
    {
        return;
    }

    const sync_guard sync{impl_->busy};
    for (const auto& position : impl_->visible(impl_->current))
    {
        auto& entry = impl_->current.at(position.region).at(position.index);
        if (position.input && entry.session && entry.session->view.get() == &view &&
            entry.focus_pending)
        {
            if (!restore(view, entry.focus) &&
                !restore(view, impl_->graph.screens.at(entry.screen).focus))
            {
                view.input().focus({});
            }

            entry.focus_pending = false;
            return;
        }
    }
}

/// @brief Cancel outstanding requests and deliver terminal lifecycle to all live screens.
bool flow_manager::shutdown(std::uint64_t frame)
{
    if (!impl_->check() || !impl_->check_frame(frame))
    {
        return false;
    }

    const sync_guard sync{impl_->busy};
    impl_->clear_candidate();
    impl_->failure.reset();
    impl_->candidate.emplace(
        detail::flow_candidate{detail::flow_stacks(impl_->current.size()), {}, nullptr});
    impl_->admission->busy = true;
    impl_->publish(frame);
    impl_->clear_candidate();
    impl_->closed = true;
    return !impl_->failure;
}
} // namespace atlas::ui_content
