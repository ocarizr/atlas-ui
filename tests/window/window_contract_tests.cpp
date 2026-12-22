/** @file @brief Platform-neutral window configuration invariants. */
#include "presentation_endpoint.hpp"
#include <atlas/window/window.hpp>
#include <future>
#include <gtest/gtest.h>

namespace atlas::window::tests
{
/// @brief Even the private lease must not dispatch or mutate the owner's window.
template <class T>
concept owner_operation =
    requires(T& window) { window.poll(); } || requires(T& window) { window.resize(1, 1); } ||
    requires(T& window) { window.close(); } || requires(T& window) { window.cancel_close(); } ||
    requires(T& window) { window.wait(0); } || requires(T& window) { window.take_input(); };
static_assert(owner_operation<detail::window_backend>);
static_assert(!owner_operation<detail::presentation_endpoint>);
static_assert(!owner_operation<decltype(detail::window_access::retain(
                  std::declval<const presentation_target&>()))::element_type>);

/// @brief Observe the last release separately from cross-thread snapshot reads.
struct observed_target final : detail::presentation_backend
{
    explicit observed_target(std::thread::id& owner) : released(owner)
    {
    } ///< Capture release.

    ~observed_target() override
    {
        released = std::this_thread::get_id();
    } ///< Record destruction.

    window_state state() const override
    {
        return {};
    } ///< Initial snapshot.

    void* native_handle() const override
    {
        return nullptr;
    } ///< No native operations required.

    std::thread::id& released; ///< Outlives both endpoints.
};

/// @brief The owner retains the final native reference after the worker drops its lease.
TEST(window_contract_tests, handoff_keeps_last_release_on_owner)
{
    std::thread::id released;
    auto endpoint = std::make_shared<detail::presentation_endpoint>(
        std::make_shared<observed_target>(released));
    window_state updated{};
    updated.width = 42;
    endpoint->publish(updated);
    auto read = std::async(std::launch::async,
                           [lease = endpoint]() mutable
                           {
                               const auto snapshot = lease->state();
                               lease.reset();
                               return snapshot;
                           });
    EXPECT_EQ(read.get().width, 42U);
    EXPECT_EQ(released, std::thread::id{});
    endpoint.reset();
    EXPECT_EQ(released, std::this_thread::get_id());
}

/// @brief Invalid initial client extents must fail before platform allocation.
class invalid_window_test : public ::testing::TestWithParam<std::uint32_t>
{
};

/// @brief Zero and unrepresentable window sizes are rejected independently of platform support.
TEST_P(invalid_window_test, rejects_invalid_initial_size)
{
    window_options options;
    options.width = GetParam();
    EXPECT_THROW(options.validate(), std::invalid_argument);
    EXPECT_THROW(window{options}, std::invalid_argument);
}

INSTANTIATE_TEST_SUITE_P(bounds, invalid_window_test, ::testing::Values(0U, 0xffffffffU));

/// @brief Embedded terminators cannot silently change the title passed to a native API.
TEST(window_contract_tests, rejects_ambiguous_title)
{
    window_options options;
    options.title = std::string{"Atlas\0hidden", 12};
    EXPECT_THROW(options.validate(), std::invalid_argument);
}

/// @brief Valid configuration is independent of whether a native backend was selected.
TEST(window_contract_tests, accepts_default_configuration)
{
    EXPECT_NO_THROW(window_options{}.validate());
    if (!backend_available())
    {
        EXPECT_THROW(window{}, std::runtime_error);
    }
}
} // namespace atlas::window::tests
