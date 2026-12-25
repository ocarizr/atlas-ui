/** @file @brief Stage ordinary focus, semantic and drag metadata with generated subtrees. */
#include "virtual_input_edit.hpp"
#include <tuple>

namespace atlas::ui::detail
{
/// @brief Clone only configuration; live focus, captured geometry and input phase remain untouched.
input_session& input_edit::configuration(element_tree& draft)
{
    if (!configuration_)
    {
        auto candidate = std::make_unique<input_session>(
            draft, input_.impl_->limits, input_.impl_->memory, input_.impl_->destinations);
        if (!candidate->initialization())
        {
            configuration_ = std::move(candidate);
            return *configuration_;
        }

        auto& target = *candidate->impl_;
        const auto& source = *input_.impl_;
        target.bindings = bindings_;
        std::sort(target.bindings.begin(), target.bindings.end(),
                  [](const auto& a, const auto& b)
                  {
                      return std::tie(a.target.index, a.target.generation) <
                             std::tie(b.target.index, b.target.generation);
                  });
        target.focus_nodes = source.focus_nodes;
        target.focus_scopes = source.focus_scopes;
        target.accessible = source.accessible;
        target.drag_sources = source.drag_sources;
        target.drop_targets = source.drop_targets;
        target.focus_actions = source.focus_actions;
        target.focus_keyboard = source.focus_keyboard;
        target.keyboard_activation = source.keyboard_activation;
        rebase(*candidate, target.session);
        configuration_ = std::move(candidate);
    }

    return *configuration_;
}

/// @brief Publication may not import a draft that has started routing events.
frame_status input_edit::validate_configuration() const
{
    if (configuration_)
    {
        return require_idle(*configuration_);
    }

    return {};
}

/// @brief Translate every stored physical reference without allocating or invoking user code.
void input_edit::rebase(input_session& input, std::uint64_t session)
{
    auto& state = *input.impl_;
    const auto translate = [session](element_handle& handle)
    {
        if (handle.generation)
        {
            handle.session = session;
        }
    };
    for (auto& binding : state.bindings)
    {
        translate(binding.target);
    }

    for (auto& node : state.focus_nodes)
    {
        translate(node.target);
        for (auto& destination : node.options.destinations)
        {
            translate(destination);
        }
    }

    for (auto& scope : state.focus_scopes)
    {
        translate(scope.target);
        translate(scope.remembered);
    }

    for (auto& value : state.accessible)
    {
        translate(value.first);
    }

    for (auto& value : state.drag_sources)
    {
        translate(value.first);
    }

    for (auto& value : state.drop_targets)
    {
        translate(value.first);
    }
}
} // namespace atlas::ui::detail
