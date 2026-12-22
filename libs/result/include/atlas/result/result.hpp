/**
 * @file
 * @brief Explicit, single-state C++20 success or failure transport.
 */
#pragma once
#include <type_traits>
#include <utility>
#include <variant>

namespace atlas
{
/// @brief Stored objects can always be transferred and cleaned up without unwinding.
template <class T>
concept result_payload = std::is_object_v<T> && std::is_nothrow_move_constructible_v<T> &&
                         std::is_nothrow_destructible_v<T>;

/// @brief Move construction preserves the source branch. Assignment cannot replace a live branch.
template <class T, result_payload E>
    requires(std::is_same_v<T, void> || result_payload<T>)
class [[nodiscard]] result final
{
    /// @brief Void completion needs no payload.
    using stored = std::conditional_t<std::is_void_v<T>, std::monostate, T>;
    std::variant<stored, E> state_; ///< Indexed construction distinguishes identical alternatives.

    /// @brief Only constrained factories can select a branch.
    template <std::size_t I, class... Args>
    explicit constexpr result(std::in_place_index_t<I> index, Args&&... args) noexcept
        : state_(index, std::forward<Args>(args)...)
    {
    }

  public:
    /// @brief Keep ownership explicit even for copyable payloads.
    result(const result&) = delete;
    /// @brief Forbid replacement by copy.
    result& operator=(const result&) = delete;
    /// @brief Transfer the active payload without changing either discriminator.
    result(result&&) noexcept = default;
    /// @brief Forbid replacement by move.
    result& operator=(result&&) = delete;
    /// @brief Destroy just the active alternative.
    ~result() = default;

    /// @brief Construct the value in place, or complete without a value for void.
    template <class... Args>
        requires(std::is_void_v<T> ? sizeof...(Args) == 0
                                   : std::is_nothrow_constructible_v<T, Args...>)
    static constexpr result success(Args&&... args) noexcept
    {
        return result(std::in_place_index<0>, std::forward<Args>(args)...);
    }

    /// @brief Construct a domain error in place.
    template <class... Args>
        requires std::is_nothrow_constructible_v<E, Args...>
    static constexpr result failure(Args&&... args) noexcept
    {
        return result(std::in_place_index<1>, std::forward<Args>(args)...);
    }

    /// @brief True for success, including void completion.
    [[nodiscard]] constexpr bool has_value() const noexcept
    {
        return state_.index() == 0;
    }

    /// @brief Borrow the value while this result lives, or return null on failure.
    [[nodiscard]] constexpr T* value_if() & noexcept
        requires(!std::is_void_v<T>)
    {
        return std::get_if<0>(&state_);
    }

    /// @brief Read the stored value on success.
    [[nodiscard]] constexpr const T* value_if() const& noexcept
        requires(!std::is_void_v<T>)
    {
        return std::get_if<0>(&state_);
    }

    /// @brief Borrow the error while this result lives, or return null on success.
    [[nodiscard]] constexpr E* error_if() & noexcept
    {
        return std::get_if<1>(&state_);
    }

    /// @brief Read the stored error on failure.
    [[nodiscard]] constexpr const E* error_if() const& noexcept
    {
        return std::get_if<1>(&state_);
    }

    /// @brief Never borrow a value from a temporary.
    const T* value_if() const&& = delete;
    /// @brief Never borrow an error from a temporary.
    const E* error_if() const&& = delete;
};
} // namespace atlas
