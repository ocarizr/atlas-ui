/**
 * @file
 * @brief Owner-affine locale publication and cleanup-safe change subscriptions.
 */
#pragma once
#include <atlas/localization/catalog.hpp>
#include <memory>
#include <stop_token>
#include <type_traits>

namespace atlas::localization
{
namespace detail
{
struct context_state; ///< Private owner state.
struct observer;      ///< Shared cancellation record.
} // namespace detail

/// @brief A name resolved once against one context's stable fallback-key schema.
struct message_key
{
    std::uint64_t context = 0; ///< Foreign contexts are rejected.
    std::uint32_t index = 0;   ///< Compact immutable key index.
};

/// @brief Owned resolution remains usable after reload, language change or context destruction.
struct resolved_text
{
    std::string text;   ///< UTF-8 message; plural selection does not interpolate parameters.
    std::string locale; ///< Translation locale, including when fallback supplied the text.
    text_direction direction{}; ///< Direction of the actual translation.
    std::uint64_t revision = 0; ///< Published context generation.
};

/// @brief Successful publication buffer requests, excluding returned strings and subscriber code.
struct publication_statistics
{
    std::uint64_t calls = 0;           ///< Translation index and observer batch allocations.
    std::uint64_t requested_bytes = 0; ///< Requested payload bytes before allocator overhead.
};

/// @brief Move-only cancellation token; destruction never invokes user code.
class subscription
{
  public:
    subscription() = default; ///< An empty token owns no registration.
    ~subscription(); ///< Disable delivery even if a notification batch is already captured.
    subscription(subscription&&) noexcept;                 ///< Transfer cancellation ownership.
    subscription& operator=(subscription&&) noexcept;      ///< Cancel the previous registration.
    subscription(const subscription&) = delete;            ///< Registrations have one owner.
    subscription& operator=(const subscription&) = delete; ///< No aliasing cancellation tokens.
    void reset() noexcept; ///< Safe after the context has been destroyed.
  private:
    friend class context; ///< Only the context creates registrations.
    explicit subscription(std::shared_ptr<detail::observer> observer); ///< Retain cancellation.
    std::shared_ptr<detail::observer> observer_; ///< Does not retain its context.
};

/// @brief One owner thread selects a language and publishes a validated replacement table.
class context final
{
  public:
    using created =
        catalog_result<std::unique_ptr<context>>; ///< Own a complete initial publication.

    /// @brief Admit only nonthrowing cardinal selectors before publishing revision one.
    template <class Rule = decltype(&select_plural)>
        requires std::is_nothrow_invocable_r_v<plural_result, Rule&, std::string_view, double>
    static created create(definition source, Rule selector = select_plural,
                          const diagnostics::services& sinks = {}) noexcept
    {
        return start(std::move(source), std::move(selector), sinks);
    }

    ~context();                       ///< Disable registrations without calling subscribers.
    context(const context&) = delete; ///< No process-global mutable locale state.
    context& operator=(const context&) = delete; ///< Use separate editor and preview contexts.
    [[nodiscard]] catalog_result<message_key>
    key(std::string_view name) const noexcept; ///< Resolve once; unknown keys fail.
    [[nodiscard]] catalog_result<resolved_text> resolve(message_key key,
                                                        std::optional<double> count = {})
        const noexcept; ///< Plurals require an explicit finite count.
    [[nodiscard]] catalog_result<std::string>
    selected_language() const noexcept; ///< Requested tag, not fallback provenance.
    [[nodiscard]] catalog_result<std::uint64_t>
    revision() const noexcept; ///< No-op selection does not increment it.
    /// @brief Sample the cumulative buffer census on the creating thread.
    [[nodiscard]] catalog_result<publication_statistics> publication_stats() const noexcept;
    validation_result select(
        std::string_view language) noexcept; ///< Publish on the owner at a caller's frame boundary.
    validation_result
    reload(definition source,
           const std::stop_token& stop = {}) noexcept; ///< Same key schema; atomic failure.

    /// @brief Subscribe to revisions; callbacks may resolve text but cannot mutate this context.
    /// Return false to report a failed observer without rolling back the publication.
    template <class Callback>
        requires std::is_nothrow_invocable_r_v<bool, Callback&, std::uint64_t>
    catalog_result<subscription> observe(Callback callback) noexcept
    {
        return subscribe(std::move(callback));
    }

  private:
    explicit context(std::shared_ptr<detail::context_state> state) noexcept
        : state_(std::move(state))
    {
    } ///< Only constructed after admission.

    static created start(definition source, plural_selector selector,
                         const diagnostics::services&
                             sinks) noexcept; ///< Erase selector after checking its signature.
    catalog_result<subscription>
    subscribe(std::function<bool(std::uint64_t)>
                  callback) noexcept; ///< Bind a validated callback to its cancellation token.
    std::shared_ptr<detail::context_state> state_; ///< Private validated tables and owner guards.
};
} // namespace atlas::localization
