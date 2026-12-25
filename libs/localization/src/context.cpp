/** @file @brief Checked per-context key resolution and cardinal translation selection. */
#include "state.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <new>

namespace atlas::localization
{
namespace
{
/// @brief Allocate key ownership identities without permitting rollover/reuse.
std::uint64_t next_identity() noexcept
{
    static std::atomic<std::uint64_t> next{1};
    auto value = next.load();
    do
    {
        if (value == std::numeric_limits<std::uint64_t>::max())
        {
            return 0;
        }
    } while (!next.compare_exchange_weak(value, value + 1));

    return value;
}
} // namespace

/// @brief Construction validates native or XML-built definitions through the same entry point.
context::created context::start(definition source, plural_selector selector,
                                const diagnostics::services& sinks) noexcept
{
    diagnostics::operation_measurement scope{sinks, {"localization.construct", "localization.cpu"}};
    const auto fail = [&](catalog_error error) noexcept
    {
        scope.fail();
        return created::failure(error);
    };
    if (!selector)
    {
        return fail({catalog_errc::invalid_selector, catalog_operation::context});
    }

    const auto prepared = detail::prepare(std::move(source));
    if (const auto* error = prepared.error_if())
    {
        return fail(*error);
    }

    auto state = std::make_shared<detail::context_state>();
    state->identity = next_identity();
    if (!state->identity)
    {
        return fail({catalog_errc::exhausted, catalog_operation::context});
    }

    state->sinks = sinks;
    state->selector = std::move(selector);
    state->revision = 0;
    const auto& tables = *prepared.value_if();
    const auto published = state->publish(tables, tables->data.fallback);
    if (const auto* error = published.error_if())
    {
        return fail(*error);
    }

    std::unique_ptr<context> owner{new (std::nothrow) context{std::move(state)}};
    if (!owner)
    {
        return fail({catalog_errc::exhausted, catalog_operation::context});
    }

    return created::success(std::move(owner));
}

/// @brief No callbacks are emitted during context teardown.
context::~context()
{
    for (const auto& observer : state_->observers)
    {
        if (auto live = observer.lock())
        {
            live->active = false;
        }
    }
}

/// @brief Resolve source names only during binding construction.
catalog_result<message_key> context::key(std::string_view name) const noexcept
{
    const auto access = state_->check();
    if (const auto* error = access.error_if())
    {
        return catalog_result<message_key>::failure(*error);
    }

    const auto& keys = state_->tables->keys;
    const auto found = std::lower_bound(keys.begin(), keys.end(), name);
    if (found == keys.end() || *found != name)
    {
        return catalog_result<message_key>::failure(
            catalog_error{catalog_errc::unknown_key, catalog_operation::key});
    }

    return catalog_result<message_key>::success(
        message_key{state_->identity, static_cast<std::uint32_t>(found - keys.begin())});
}

/// @brief A compact handle indexes the already-resolved translation and its locale.
catalog_result<resolved_text> context::resolve(message_key key,
                                               std::optional<double> count) const noexcept
{
    const auto state = state_;
    const auto access = state->check();
    if (const auto* error = access.error_if())
    {
        return catalog_result<resolved_text>::failure(*error);
    }

    diagnostics::operation_measurement scope{state->sinks,
                                             {"localization.resolve", "localization.cpu"}};
    const auto fail = [&](catalog_error error) noexcept
    {
        scope.fail();
        return catalog_result<resolved_text>::failure(error);
    };
    if (key.context != state->identity || key.index >= state->tables->keys.size())
    {
        return fail({catalog_errc::invalid_handle, catalog_operation::select});
    }

    if (count && !std::isfinite(*count))
    {
        return fail({catalog_errc::nonfinite_count, catalog_operation::select});
    }

    // Retain the source snapshot even if a custom selector replaces the catalog.
    const auto snapshot = state->tables;
    const auto generation = state->revision;
    const auto [table, entry] = state->resolved[key.index];
    const std::string* text = nullptr;
    if (entry->text)
    {
        text = &*entry->text;
    }
    else
    {
        if (!count)
        {
            return fail({catalog_errc::missing_count, catalog_operation::select});
        }

        const auto selection = state->selector(table->tag, *count);
        if (const auto* error = selection.error_if())
        {
            return fail(*error);
        }

        const auto category = *selection.value_if();
        if (category > plural_category::other)
        {
            return fail({catalog_errc::invalid_selector, catalog_operation::select});
        }

        const auto& form = entry->forms[static_cast<std::size_t>(category)];
        text = form ? &*form : &*entry->forms[5];
    }

    return catalog_result<resolved_text>::success(
        resolved_text{*text, table->tag, table->direction, generation});
}

/// @brief Return a copy so later publications cannot invalidate a borrowed tag.
catalog_result<std::string> context::selected_language() const noexcept
{
    const auto access = state_->check();
    if (const auto* error = access.error_if())
    {
        return catalog_result<std::string>::failure(*error);
    }

    return catalog_result<std::string>::success(std::string{state_->selected});
}

/// @brief Read committed revision only on the owner.
catalog_result<std::uint64_t> context::revision() const noexcept
{
    const auto access = state_->check();
    if (const auto* error = access.error_if())
    {
        return catalog_result<std::uint64_t>::failure(*error);
    }

    return catalog_result<std::uint64_t>::success(state_->revision);
}

/// @brief Return cumulative requests from publication storage alone.
catalog_result<publication_statistics> context::publication_stats() const noexcept
{
    const auto access = state_->check();
    if (const auto* error = access.error_if())
    {
        return catalog_result<publication_statistics>::failure(*error);
    }

    return catalog_result<publication_statistics>::success(state_->allocations);
}

/// @brief Normalize and prepare complete fallback slots before a locale swap.
validation_result context::select(std::string_view language) noexcept
{
    auto state = state_;
    auto access = state->check(true);
    if (!access.has_value() || language == state->selected)
    {
        return access;
    }

    auto tag = normalize_tag(language);
    if (const auto* error = tag.error_if())
    {
        return validation_result::failure(*error);
    }

    if (*tag.value_if() == state->selected)
    {
        return validation_result::success();
    }

    return state->publish(state->tables, std::move(*tag.value_if()));
}

/// @brief Reload cannot change the binding schema or publish a cancelled candidate.
validation_result context::reload(definition source, const std::stop_token& stop) noexcept
{
    auto state = state_;
    auto access = state->check(true);
    if (!access.has_value())
    {
        return access;
    }

    diagnostics::operation_measurement scope{state->sinks,
                                             {"localization.reload", "localization.cpu"}};
    const auto fail = [&](catalog_error error) noexcept
    {
        scope.fail();
        return validation_result::failure(error);
    };
    if (stop.stop_requested())
    {
        return fail({catalog_errc::cancelled, catalog_operation::publish});
    }

    auto candidate = detail::prepare(std::move(source));
    if (const auto* error = candidate.error_if())
    {
        return fail(*error);
    }

    if ((*candidate.value_if())->keys != state->tables->keys)
    {
        return fail({catalog_errc::schema_changed, catalog_operation::publish});
    }

    if (stop.stop_requested())
    {
        return fail({catalog_errc::cancelled, catalog_operation::publish});
    }

    auto published = state->publish(std::move(*candidate.value_if()), state->selected);
    if (!published.has_value())
    {
        scope.fail();
    }

    return published;
}
} // namespace atlas::localization
