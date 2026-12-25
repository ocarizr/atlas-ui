/** @file @brief Borrowed read capabilities and transactional model/native-work producers. */
#include "callable_state.hpp"

namespace atlas::scripting::detail
{
/// @brief Reject forbidden side effects before staging or dispatching anything.
bool call_scope::demand()
{

    if (read_only)
    {
        detail::reject(&failure, "Navigation conditions are read-only");
        return false;
    }

    if (commands.size() + requests.size() >= limits.max_commands)
    {
        detail::reject(&failure, "Callable command budget exhausted");
        return false;
    }

    return !failure;
}
} // namespace atlas::scripting::detail

namespace atlas::scripting
{
/// @brief Only an active owner invocation may lend this capability.
condition_context::condition_context(detail::call_scope& scope) : scope_{scope}
{
}

/// @brief Native and Lua producers share the same scoped demand storage.
action_context::action_context(detail::call_scope& scope) : condition_context{scope}
{
}

/// @brief Read committed values; staged writes are intentionally not visible during dispatch.
void condition_context::fail(std::string_view reason) const noexcept
{
    detail::reject(&scope_.failure, reason);
}

/// @brief Resolve a scoped field and record any missing value on this invocation.
std::optional<mvvm::value> condition_context::get(std::string_view field) const
{
    auto result = scope_.model.read(scope_.model.description().field(field));
    if (!result)
    {
        fail("unknown callable field");
    }

    return result;
}

/// @brief Queue only owned scalar data; model submission performs complete schema preflight.
bool action_context::set(std::string_view field, mvvm::value value)
{

    if (!scope_.demand())
    {
        fail("invalid callable input");
        return false;
    }

    if (!detail::validate_values(std::span{&value, 1}, scope_.limits.max_text_bytes))
    {
        fail("invalid callable input");
        return false;
    }

    scope_.commands.push_back(
        {scope_.model.description().field(field), mvvm::update_kind::assign, {std::move(value)}});
    return true;
}

/// @brief A model action executes at the later ViewModel synchronization phase.
bool action_context::invoke(std::string_view action, std::span<const mvvm::value> arguments)
{

    if (!scope_.demand())
    {
        fail("invalid callable input");
        return false;
    }

    if (!detail::validate_values(arguments, scope_.limits.max_text_bytes))
    {
        fail("invalid callable input");
        return false;
    }

    scope_.commands.push_back({scope_.model.description().action(action),
                               mvvm::update_kind::assign,
                               {arguments.begin(), arguments.end()}});
    return true;
}

/// @brief Event listeners are not invoked from the producer callback.
bool action_context::emit(std::string_view event, std::span<const mvvm::value> arguments)
{

    if (!scope_.demand())
    {
        fail("invalid callable input");
        return false;
    }

    if (!detail::validate_values(arguments, scope_.limits.max_text_bytes))
    {
        fail("invalid callable input");
        return false;
    }

    scope_.commands.push_back({scope_.model.description().event(event),
                               mvvm::update_kind::assign,
                               {arguments.begin(), arguments.end()}});
    return true;
}

/// @brief Heavy work is a value-only request, never a blocking operation in the callback.
bool action_context::request(std::string_view operation, std::span<const mvvm::value> arguments)
{

    if (!scope_.demand())
    {
        fail("invalid callable input");
        return false;
    }

    if (!mvvm::validate_text(operation, 128))
    {
        fail("invalid callable input");
        return false;
    }

    if (operation.empty())
    {
        fail("Callable work requires an operation");
        return false;
    }

    if (!detail::validate_values(arguments, scope_.limits.max_text_bytes))
    {
        fail("invalid callable input");
        return false;
    }

    scope_.requests.push_back(
        {0, std::string{operation}, {arguments.begin(), arguments.end()}, {}});
    return true;
}
} // namespace atlas::scripting
