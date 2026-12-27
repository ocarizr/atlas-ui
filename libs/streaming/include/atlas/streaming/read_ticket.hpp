/**
 * @file
 * @brief Repeatable observations of asynchronous storage and CPU delivery.
 */
#pragma once
#include <atlas/jobs/job_result.hpp>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

namespace atlas::streaming
{
/// @brief Refusal before publication is separate from acquisition and callback failure.
enum class admission_errc : std::uint8_t
{
    missing_completion, ///< No callback to receive the result.
    read_limit,         ///< The requested read exceeds a caller or streamer size bound.
    closed,             ///< The coordinator has started draining the streamer.
    request_limit,      ///< Every request slot is occupied.
    resident_limit,     ///< Retained output or active reads occupy the byte budget.
    temporary_limit,    ///< Bundle transfers cannot reserve the required scratch storage.
    missing_asset,      ///< No matching persistent identity belongs to the mount.
    type_mismatch,      ///< The persistent identity refers to a different asset type.
    stale_revision,     ///< The caller expected a different generation.
    out_of_range        ///< The exact range extends beyond the logical asset.
};

/// @brief Acquisition failures, independent of whether the consumer accepted the result.
enum class read_errc : std::uint8_t
{
    wrong_thread,      ///< Setup reads are coordinator-only.
    rejected,          ///< Storage admission was refused.
    cancelled,         ///< Cooperative stop observed before delivery began.
    source_changed,    ///< A registered generation changed.
    not_found,         ///< No registered asset for the requested key.
    out_of_range,      ///< Exact range exceeds the source.
    invalid_data,      ///< Missing backing bytes or damaged bundle data.
    io_error,          ///< Failure opening or reading storage.
    out_of_memory,     ///< Output allocation failed.
    capacity_exceeded, ///< Memory copy children could not be admitted.
    internal_error     ///< Unexpected copy failure.
};

/// @brief Terminal state of the accepted delivery.
enum class delivery_status : std::uint8_t
{
    delivered,         ///< The consumer handled bytes or an acquisition error.
    callback_failed,   ///< The consumer reported a failure or threw.
    dispatch_rejected, ///< No CPU delivery could be scheduled.
    wrong_thread,      ///< Blocking observation attempted by a worker or observer.
    not_admitted,      ///< The immediate refusal is available without a wait.
    invalid_ticket     ///< No accepted read is associated with this handle.
};

/// @brief Bounded ticket snapshot. A delivered read may carry an acquisition error.
struct read_outcome
{
    delivery_status delivery{delivery_status::invalid_ticket}; ///< Independent delivery status.
    std::optional<read_errc> failure{};                        ///< Acquisition error, if known.
    std::optional<jobs::job_failure> delivery_error{};         ///< Callback or dispatch cause.

    std::optional<admission_errc> refusal{}; ///< Reason a direct request was never scheduled.

    /// @brief True when the consumer completed normally, including on acquisition failure.
    [[nodiscard]] bool delivered() const noexcept
    {
        return delivery == delivery_status::delivered;
    }
};

namespace detail
{
struct ticket_state;   ///< Shared signal independent of source and payload lifetime.
struct read_operation; ///< Admission owner creating the observation handle.
} // namespace detail

/// @brief Movable observation of an accepted read or immediate refusal. Destruction neither cancels
/// nor waits.
class read_ticket
{
  public:
    read_ticket() = default; ///< No associated read.

    read_ticket(read_ticket&& other) noexcept
        : refusal_{std::exchange(other.refusal_, std::nullopt)}, state_{std::move(other.state_)}
    {
    } ///< Transfer observation.

    read_ticket& operator=(read_ticket&& other) noexcept
    {
        if (this != &other)
        {
            state_ = std::move(other.state_);
            refusal_ = std::exchange(other.refusal_, std::nullopt);
        }

        return *this;
    } ///< Replace observation.

    read_ticket(const read_ticket&) = delete;            ///< Single owner of a consumable ticket.
    read_ticket& operator=(const read_ticket&) = delete; ///< Transfer explicitly.

    /// @brief Whether this ticket refers to an accepted read.
    [[nodiscard]] bool valid() const noexcept
    {
        return static_cast<bool>(state_);
    }

    /// @brief Observe completion without waiting, including from workers.
    [[nodiscard]] bool ready() const;
    /// @brief Observe the published outcome without blocking. Empty while pending or after
    /// consumption.
    [[nodiscard]] std::optional<read_outcome> poll() const;
    /// @brief Coordinator-only repeatable observation. Rejects job contexts even if ready.
    [[nodiscard]] read_outcome wait() const;
    /// @brief Coordinator-only bounded wait. False for timeout or an empty ticket.
    [[nodiscard]] bool wait_for(std::chrono::milliseconds timeout) const;
    /// @brief Consume the ticket on a coordinator and return the terminal delivery and acquisition
    /// status.
    read_outcome get();

    /// @brief Register one nonblocking notification, invoked inline if already retired.
    /// @return False for an invalid ticket, empty observer or duplicate registration.
    template <class Observer>
        requires(std::is_nothrow_invocable_v<Observer&, read_outcome> &&
                 std::same_as<std::invoke_result_t<Observer&, read_outcome>, void>)
    [[nodiscard]] bool then(Observer observer) const
    {
        return observe(std::move(observer));
    }

  private:
    friend struct detail::read_operation;
    friend class asset_streamer;

    /// @brief No shared state, callback or budget is retained on refusal.
    explicit read_ticket(admission_errc cause) noexcept : refusal_{cause}
    {
    }

    std::optional<admission_errc> refusal_; ///< Immediate result before publication.

    /// @brief Share only publication state with the operation.
    explicit read_ticket(std::shared_ptr<detail::ticket_state> state) : state_{std::move(state)}
    {
    }

    /// @brief Synchronize registration with one-shot publication.
    bool observe(std::function<void(read_outcome)> observer) const;
    std::shared_ptr<detail::ticket_state> state_; ///< Signal and bounded result.
};

/// @brief Adapt legacy void consumers and explicit job failures without losing typed outcomes.
template <class... Args> class completion_callback
{
  public:
    completion_callback() = default; ///< An empty callback fails admission.

    /// @brief Preserve explicit results across type erasure and catalog forwarding.
    template <class Function>
        requires(!std::same_as<std::decay_t<Function>, completion_callback> &&
                 std::invocable<Function&, Args...> &&
                 (std::same_as<std::invoke_result_t<Function&, Args...>, void> ||
                  (std::same_as<std::invoke_result_t<Function&, Args...>, jobs::job_result> &&
                   std::is_nothrow_invocable_v<Function&, Args...>)))
    completion_callback(Function function)
    {
        if constexpr (std::same_as<std::invoke_result_t<Function&, Args...>, void>)
        {
            if constexpr (std::is_pointer_v<Function> ||
                          std::same_as<Function, std::function<void(Args...)>>)
            {
                if (!function)
                {
                    return;
                }
            }

            body_ = [call = std::move(function)](Args... args) mutable
            {
                std::invoke(call, std::move(args)...);
                return jobs::job_result::success();
            };
        }
        else
        {
            body_ = std::move(function);
        }
    }

    /// @brief Check for an empty consumer before reserving bytes.
    explicit operator bool() const noexcept
    {
        return static_cast<bool>(body_);
    }

    /// @brief Deliver the result exactly once.
    [[nodiscard]] jobs::job_result operator()(Args... args) const
    {
        return body_(std::move(args)...);
    }

  private:
    friend class catalog_streamer;

    /// @brief Bind a validated stamp without erasing the consumer's explicit job result.
    template <class Stamp>
    completion_callback(Stamp stamp, completion_callback<Stamp, Args...> consumer)
        : body_{[stamp, consumer = std::move(consumer)](Args... args)
                {
                    return consumer(stamp, std::move(args)...);
                }}
    {
    }

    std::function<jobs::job_result(Args...)> body_; ///< Retained only through delivery.
};
} // namespace atlas::streaming
