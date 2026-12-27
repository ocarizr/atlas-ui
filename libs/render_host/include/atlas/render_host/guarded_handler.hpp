/**
 * @file
 * @brief Bind caller-owned graphics operations to checked frame callbacks.
 */
#pragma once
#include <atlas/render_host/render_loop.hpp>

namespace atlas::render_host
{
namespace detail
{
/// @brief Each guarded operation reports independently so a failed drain never skips shutdown.
template <class Channel, class Graphics, class Guard>
class guarded_handler final : public Channel::handler
{
  public:
    /// @brief Retain the graphics implementation and its application boundary on the render thread.
    guarded_handler(std::unique_ptr<Graphics> graphics, Guard guard)
        : graphics_(std::move(graphics)), guard_(std::move(guard))
    {
    }

    bool render(const typename Channel::snapshot& frame) noexcept override
    {
        return invoke(
            [&]
            {
                return graphics_->render(frame);
            });
    } ///< Run one borrowed frame synchronously.

    bool drain() noexcept override
    {
        return invoke(
            [this]
            {
                return graphics_->drain();
            });
    } ///< Report a failed graphics wait.

    bool shutdown() noexcept override
    {
        return invoke(
            [this]
            {
                return graphics_->shutdown();
            });
    } ///< Preserve the first cause when teardown fails too.

  private:
    /// @brief A checked operation must succeed independently of the synchronous boundary.
    template <class Operation> bool invoke(Operation operation) noexcept
    {
        if constexpr (std::is_void_v<std::invoke_result_t<Operation&>>)
        {
            return guard_(operation);
        }
        else
        {
            static_assert(std::is_same_v<std::invoke_result_t<Operation&>, bool>);
            bool accepted = false;
            return guard_(
                       [&]
                       {
                           accepted = operation();
                       }) &&
                   accepted;
        }
    }

    std::unique_ptr<Graphics> graphics_; ///< Worker-affine state.
    Guard guard_; ///< The caller supplies a synchronous nonthrowing invocation boundary.
};

/// @brief Checked callback implementations already report their own status.
struct direct_call
{
    template <class Operation> bool operator()(Operation&& operation) const noexcept
    {
        operation();
        return true;
    } ///< Dispatch inline on the render coordinator.
};
} // namespace detail

/// @brief Adapt a graphics object whose operations require an application-specific failure
/// boundary. The guard invokes its argument synchronously and returns true only on success.
template <class Channel, class Create, class Guard = detail::direct_call>
    requires std::is_nothrow_invocable_r_v<bool, Guard&, void (*)()>
typename Channel::factory guarded_factory(Create create, Guard guard = {})
{
    return
        [create = std::move(create),
         guard = std::move(guard)]() mutable noexcept -> std::unique_ptr<typename Channel::handler>
    {
        using graphics =
            typename std::invoke_result_t<Create&>::element_type; ///< Thread-owned graphics
                                                                  ///< implementation.
        std::unique_ptr<typename Channel::handler> result;
        const bool initialized = guard(
            [&]
            {
                auto target = create();
                if (target)
                {
                    result = std::make_unique<detail::guarded_handler<Channel, graphics, Guard>>(
                        std::move(target), guard);
                }
            });
        if (!initialized)
        {
            return {};
        }

        return result;
    };
}
} // namespace atlas::render_host
