/** @file @brief Bounded transactional interaction changes for recycled rows. */
#include "virtual_input_edit.hpp"
#include "preparation_limit.hpp"
#include <tuple>

namespace atlas::ui::detail
{
/// @brief Validate the shared composition boundary before jobs, source callbacks or allocation.
frame_status input_edit::require_idle(input_session& input, std::uint64_t session)
{
    if (!input.impl_)
    {
        return input.initialization();
    }

    if (const auto status = input.impl_->idle(); !status)
    {
        return status;
    }

    if (session && input.impl_->session != session)
    {
        return {frame_errc::invalid_request};
    }

    return {};
}

/// @brief Prepare an idle owner registration table without publishing any changes.
input_edit::input_edit(input_session& input)
    : input_(input),
      bindings_(0, input.impl_ ? input.impl_->memory.get() : std::pmr::new_delete_resource())
{
    status_ = require_idle(input);
    if (!status_)
    {
        return;
    }

    if (!preparation_limit::admit(input.impl_->memory.get()))
    {
        status_ = {frame_errc::storage_exhausted};
        return;
    }

    bindings_.reserve(input.impl_->limits.max_bindings);
    for (const auto& value : input.impl_->bindings)
    {
        if (!value.ended)
        {
            bindings_.push_back(value);
        }
    }

    input.impl_->busy = true;
}

/// @brief Release the input owner guard on every exit.
input_edit::~input_edit()
{
    if (status_)
    {
        input_.impl_->busy = false;
    }
}

/// @brief Retain the old handler generation for ordered disable/end cleanup.
void input_edit::retire(element_handle target)
{
    for (auto& binding : bindings_)
    {
        if (binding.target == target)
        {
            binding.retiring = true;
        }
    }

    if (configuration_)
    {
        auto translated = target;
        translated.session = configuration_->impl_->session;
        for (auto& binding : configuration_->impl_->bindings)
        {
            if (binding.target == translated)
            {
                binding.retiring = true;
            }
        }
    }
}

/// @brief Virtual source rebasing replaces only this domain's physical focused-anchor compensation.
frame_status input_edit::manage_anchor(element_handle target)
{
    for (auto& binding : bindings_)
    {
        if (binding.target == target)
        {
            binding.logical_anchor = true;
            if (configuration_)
            {
                auto translated = target;
                translated.session = configuration_->impl_->session;
                for (auto& configured : configuration_->impl_->bindings)
                {
                    if (configured.target == translated)
                    {
                        configured.logical_anchor = true;
                    }
                }
            }

            return {};
        }
    }

    return {frame_errc::invalid_state};
}

/// @brief Preflight bounded unique binding admission before tree publication.
frame_status input_edit::add(element_handle target, std::shared_ptr<input_handler> handler,
                             interaction_options options)
{
    if (!target.generation || !handler ||
        std::any_of(bindings_.begin(), bindings_.end(),
                    [target](const auto& value)
                    {
                        return value.target == target;
                    }))
    {
        return {frame_errc::invalid_request};
    }

    if (bindings_.size() >= input_.impl_->limits.max_bindings)
    {
        return {frame_errc::capacity_exceeded};
    }

    bindings_.push_back({target, std::move(handler), options});
    if (configuration_)
    {
        auto translated = target;
        translated.session = configuration_->impl_->session;
        return configuration_->bind(translated, bindings_.back().handler, options);
    }

    return {};
}

/// @brief Publish completely prepared state without allocating or invoking user callbacks.
void input_edit::commit() noexcept
{
    if (configuration_)
    {
        rebase(*configuration_, input_.impl_->session);
        auto& candidate = *configuration_->impl_;
        bindings_.swap(candidate.bindings);
        input_.impl_->focus_nodes.swap(candidate.focus_nodes);
        input_.impl_->focus_scopes.swap(candidate.focus_scopes);
        input_.impl_->accessible.swap(candidate.accessible);
        input_.impl_->drag_sources.swap(candidate.drag_sources);
        input_.impl_->drop_targets.swap(candidate.drop_targets);
        input_.impl_->focus_actions = candidate.focus_actions;
        input_.impl_->focus_keyboard = candidate.focus_keyboard;
        input_.impl_->keyboard_activation = candidate.keyboard_activation;
    }

    std::sort(bindings_.begin(), bindings_.end(),
              [](const auto& a, const auto& b)
              {
                  return std::tie(a.target.index, a.target.generation) <
                         std::tie(b.target.index, b.target.generation);
              });
    input_.impl_->bindings.swap(bindings_);
}
} // namespace atlas::ui::detail
