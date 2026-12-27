/**
 * @file
 * @brief Behavioral coverage for sanitizer lifecycle with isolated scenario ownership and cleanup.
 */

#include "job_system_fixture.hpp"

#include <array>
#include <limits>
#include <type_traits>

namespace atlas::jobs::tests
{
/// @brief Detect whether the declared range type admits mutable write access.
template <typename Span>
concept writable_region = requires(Span values) { write_access(values); };
static_assert(writable_region<std::span<int>>);
static_assert(!writable_region<std::span<const int>>);
static_assert(!std::is_copy_constructible_v<access_guard>);

/// @brief Verify moved guards release exactly once and sequenced reuse is valid.
TEST_F(job_system_fixture, moved_guards_release_exactly_once_and_sequenced_reuse_is_valid)
{
    std::array<int, 1> value{};
    auto region = write_access(std::span{value});
    auto first = system.dispatcher().run("first", region,
                                         [](job_context& context, memory_access& data)
                                         {
                                             auto registration = context.try_access(data);
                                             ASSERT_NE(registration.value_if(), nullptr);
                                             auto original = std::move(*registration.value_if());
                                             auto moved = std::move(original);
                                             access_guard assigned;
                                             assigned = std::move(moved);
                                         });
    EXPECT_TRUE(system.dispatcher()
                    .after(first, "next", region,
                           [](job_context& context, memory_access& data)
                           {
                               auto guard = context.try_access(data);
                               ASSERT_TRUE(guard.has_value());
                           })
                    .wait_result()
                    .has_value());
    EXPECT_TRUE(system.sanitizer_report().diagnostics.empty());
}

/// @brief Verify overflowing regions and invalid configuration are rejected.
TEST_F(job_system_fixture, overflowing_regions_and_invalid_configuration_are_rejected)
{
    for (const auto line : {0U, 63U})
    {
        job_system disabled{1, {line, 128}};
        const auto status = disabled.initialization();
        ASSERT_NE(status.error_if(), nullptr);
        EXPECT_EQ(status.error_if()->code, job_errc::invalid_sanitizer);
        EXPECT_EQ(disabled.statistics().workers, 0U);
    }

    int value = 0;
    EXPECT_TRUE(
        system.dispatcher()
            .run("invalid", &value,
                 [](job_context& context, int*& pointer)
                 {
                     {
                         const auto registration = context.try_access(memory_access{
                             pointer, std::numeric_limits<std::size_t>::max(), access_mode::write});
                         ASSERT_NE(registration.error_if(), nullptr);
                         EXPECT_EQ(registration.error_if()->code, job_errc::invalid_access);
                     }
                     // Deliberately malformed descriptor exercises API boundary validation.
                     // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
                     const auto invalid_mode = static_cast<access_mode>(7);
                     {
                         const auto registration =
                             context.try_access(memory_access{pointer, sizeof(int), invalid_mode});
                         ASSERT_NE(registration.error_if(), nullptr);
                         EXPECT_EQ(registration.error_if()->code, job_errc::invalid_access);
                     }
                 })
            .wait_result()
            .has_value());
}

/// @brief Verify diagnostic storage is bounded without blocking valid disjoint work.
TEST_F(job_system_fixture, diagnostic_storage_is_bounded_without_blocking_valid_disjoint_work)
{
    alignas(128) std::array<int, 4> values{};
    job_system limited{2, {64, 1}};

    /// @brief Scenario state for input, isolated per test and released through RAII.
    struct input
    {
        /// @brief Scenario-owned values used to observe behavior and cleanup without sharing
        /// mutable state between tests.
        int* values;
        /// @brief Scenario-owned gate used to observe behavior and cleanup without sharing mutable
        /// state between tests.
        signal_gate* gate;
        /// @brief Scenario-owned started used to observe behavior and cleanup without sharing
        /// mutable state between tests.
        std::shared_ptr<std::promise<void>> started;
    };

    auto started = std::make_shared<std::promise<void>>();
    auto ready = started->get_future();

    /// This guard must release before the local pool destructor on every exit.
    /// @brief Scenario state for release on exit, isolated per test and released through RAII.
    struct release_on_exit
    {
        /// @brief Scenario-owned gate used to observe behavior and cleanup without sharing mutable
        /// state between tests.
        signal_gate& gate;

        /// @brief Release release on exit resources and complete its scoped cleanup.
        ~release_on_exit() noexcept
        {
            gate.open();
        }
    } release{gate};

    auto first = limited.dispatcher().run("held", input{values.data(), &gate, started},
                                          [](job_context& context, input& data)
                                          {
                                              auto guard = context.try_access(
                                                  write_access(std::span{data.values, 1}));
                                              ASSERT_TRUE(guard.has_value());
                                              data.started->set_value();
                                              data.gate->wait();
                                          });
    EXPECT_EQ(ready.wait_for(std::chrono::seconds{3}), std::future_status::ready);
    EXPECT_TRUE(limited.dispatcher()
                    .run("warnings", std::span<int>{values},
                         [](job_context& context, auto& data)
                         {
                             for (std::size_t index = 1; index < data.size(); ++index)
                             {
                                 auto guard =
                                     context.try_access(write_access(data.subspan(index, 1)));
                                 ASSERT_TRUE(guard.has_value());
                             }
                         })
                    .wait_result()
                    .has_value());
    gate.open();
    EXPECT_TRUE(first.wait_result().has_value());
    const auto report = limited.sanitizer_report();
    EXPECT_EQ(report.diagnostics.size(), report.enabled ? 1U : 0U);
    EXPECT_EQ(report.dropped, report.enabled ? 2U : 0U);
}
} // namespace atlas::jobs::tests
