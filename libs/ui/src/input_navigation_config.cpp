/** @file @brief Owner-bound sparse focus configuration with atomic validation before mutation. */
#include "input_state.hpp"

namespace atlas::ui
{
namespace
{
/// @brief No ID can ambiguously target two independent focus groups.
frame_status validate_actions(std::span<const detail::focus_scope> scopes,
                              focus_navigation_actions global,
                              std::optional<detail::focus_scope> replacement = {})
{
    const auto duplicate = [](auto ids, auto other)
    {
        for (auto id : ids)
        {
            for (auto candidate : other)
            {
                if (id && id == candidate)
                {
                    return true;
                }
            }
        }

        return false;
    };
    const auto local = detail::focus_actions(replacement ? replacement->options.actions : global);
    for (std::size_t i = 0; i < local.size(); ++i)
    {
        for (std::size_t j = i + 1; j < local.size(); ++j)
        {
            if (local[i] && local[i] == local[j])
            {
                return {frame_errc::invalid_request};
            }
        }
    }

    if (replacement && duplicate(local, detail::focus_actions(global)))
    {
        return {frame_errc::invalid_request};
    }

    for (const auto& scope : scopes)
    {
        if (replacement && scope.target == replacement->target)
        {
            continue;
        }

        if (duplicate(local, detail::focus_actions(scope.options.actions)))
        {
            return {frame_errc::invalid_request};
        }
    }

    return {};
}
} // namespace

/// @brief Keyboard traversal is explicit opt-in; semantic actions remain device-independent.
frame_status input_session::configure_navigation(focus_navigation_actions actions, bool keyboard)
{
    if (const auto status = impl_ ? impl_->idle() : initialization_; !status)
    {
        return status;
    }

    std::erase_if(impl_->focus_scopes,
                  [&](const auto& scope)
                  {
                      return !impl_->tree.contains(scope.target);
                  });
    if (const auto status = validate_actions(impl_->focus_scopes, actions); !status)
    {
        return status;
    }

    impl_->focus_actions = actions;
    impl_->focus_keyboard = keyboard;
    impl_->focus_shift = false;
    return {};
}

/// @brief Only non-default relationships allocate metadata, bounded by existing input admission.
frame_status input_session::configure_navigation(element_handle target,
                                                 const focus_navigation_options& options)
{
    if (const auto status = impl_ ? impl_->idle() : initialization_; !status)
    {
        return status;
    }

    const auto* binding = impl_->find(target);
    if (!binding || binding->retiring || binding->ended || !impl_->tree.contains(target))
    {
        return {frame_errc::invalid_request};
    }

    for (std::size_t i = 0; i < options.destinations.size(); ++i)
    {
        const auto destination = options.destinations[i];
        if ((options.blocked[i] && destination.generation) ||
            (destination.generation && !impl_->tree.contains(destination)))
        {
            return {frame_errc::invalid_request};
        }
    }

    std::erase_if(impl_->focus_nodes,
                  [&](const auto& node)
                  {
                      return !impl_->tree.contains(node.target);
                  });
    auto found = std::find_if(impl_->focus_nodes.begin(), impl_->focus_nodes.end(),
                              [&](const auto& node)
                              {
                                  return node.target == target;
                              });
    if (options == focus_navigation_options{})
    {
        if (found != impl_->focus_nodes.end())
        {
            impl_->focus_nodes.erase(found);
        }

        return {};
    }

    if (found != impl_->focus_nodes.end())
    {
        found->options = options;
        return {};
    }

    if (impl_->focus_nodes.size() >= impl_->limits.max_bindings)
    {
        return {frame_errc::capacity_exceeded};
    }

    impl_->focus_nodes.push_back({target, options});
    return {};
}

/// @brief Scope actions remember their group entry while focus moves into other content.
frame_status input_session::configure_navigation_scope(element_handle root,
                                                       focus_navigation_scope options)
{
    if (const auto status = impl_ ? impl_->idle() : initialization_; !status)
    {
        return status;
    }

    if (!impl_->tree.contains(root))
    {
        return {frame_errc::invalid_request};
    }

    std::erase_if(impl_->focus_scopes,
                  [&](const auto& scope)
                  {
                      return !impl_->tree.contains(scope.target);
                  });
    detail::focus_scope candidate{root, options};
    if (const auto status = validate_actions(impl_->focus_scopes, impl_->focus_actions, candidate);
        !status)
    {
        return status;
    }

    auto found = std::find_if(impl_->focus_scopes.begin(), impl_->focus_scopes.end(),
                              [&](const auto& scope)
                              {
                                  return scope.target == root;
                              });
    if (found != impl_->focus_scopes.end())
    {
        found->options = options;
        return {};
    }

    if (impl_->focus_scopes.size() >= impl_->limits.max_bindings)
    {
        return {frame_errc::capacity_exceeded};
    }

    impl_->focus_scopes.push_back(candidate);
    return {};
}

/// @brief Removing a group restores automatic traversal to the enclosing group/root.
frame_status input_session::reset_navigation_scope(element_handle root)
{
    if (const auto status = impl_ ? impl_->idle() : initialization_; !status)
    {
        return status;
    }

    std::erase_if(impl_->focus_scopes,
                  [&](const auto& scope)
                  {
                      return scope.target == root;
                  });
    return {};
}

/// @brief Copy author options without exposing live mutable metadata.
focus_navigation_options input_session::impl::focus_options(element_handle target) const
{
    const auto found = std::find_if(focus_nodes.begin(), focus_nodes.end(),
                                    [&](const auto& node)
                                    {
                                        return node.target == target;
                                    });
    return found == focus_nodes.end() ? focus_navigation_options{} : found->options;
}

/// @brief Locate group metadata with complete identities, never slot-only matching.
detail::focus_scope* input_session::impl::focus_scope_for(element_handle target)
{
    const auto found = std::find_if(focus_scopes.begin(), focus_scopes.end(),
                                    [&](const auto& scope)
                                    {
                                        return scope.target == target;
                                    });
    return found == focus_scopes.end() ? nullptr : &*found;
}

/// @brief Automatic search stops at a nearest explicit group, otherwise the independent root.
element_handle input_session::impl::focus_domain(element_handle target) const
{
    element_handle root{};
    for (std::size_t depth = 0; target.generation && depth < limits.max_route_depth; ++depth)
    {
        const auto* value = region(target);
        if (!value)
        {
            return {};
        }

        root = target;
        if (std::ranges::any_of(focus_scopes,
                                [&](const auto& scope)
                                {
                                    return scope.target == target;
                                }))
        {
            return target;
        }

        target = value->parent;
    }

    return root;
}
} // namespace atlas::ui
