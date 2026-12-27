/** @file @brief Active-context ownership checks and inactive access-guard retirement. */
#include "../../libs/jobs/src/execution_context.hpp"
#include "../../libs/jobs/src/scheduler_state.hpp"
#include <array>
#include <future>
#include <gtest/gtest.h>

namespace atlas::jobs::tests
{
/// @brief A zero-token guard has no registration that could require registry ownership.
TEST(context_ownership_tests, empty_guard_does_not_retain_registry_after_runtime_teardown)
{
    access_guard escaped;
    std::weak_ptr<detail::access_registry> registry;
    {
        job_system pool{1};

        /// @brief Explicit outputs are observed only after the worker and runtime join.
        struct input
        {
            access_guard* guard; ///< Retained outside the callback, but holds no live access.
            std::weak_ptr<detail::access_registry>*
                registry; ///< Observe optional storage lifetime.
        };

        EXPECT_TRUE(pool.dispatcher()
                        .run("empty", input{&escaped, &registry},
                             [](job_context& context, input& result)
                             {
                                 *result.registry = detail::current_scheduler->sanitizer;
                                 auto access = context.try_access(std::span<const memory_access>{});
                                 ASSERT_NE(access.value_if(), nullptr);
                                 *result.guard = std::move(*access.value_if());
                             })
                        .wait_result()
                        .has_value());
    }
    EXPECT_TRUE(registry.expired());
}

/// @brief A saved context cannot substitute an active callback even while its old result exists.
TEST(context_ownership_tests, retained_context_is_rejected_inside_another_callback)
{
    job_system pool{1};
    std::optional<job_context> saved;
    auto first = pool.dispatcher().run("first", &saved,
                                       [](job_context& context, auto& target)
                                       {
                                           target->emplace(context);
                                       });
    EXPECT_TRUE(first.wait_result().has_value());
    EXPECT_TRUE(pool.dispatcher()
                    .run("second", &saved,
                         [](job_context&, auto& target)
                         {
                             if (!*target)
                             {
                                 ADD_FAILURE() << "First task failed to supply context";
                                 return;
                             }

                             const auto& stale = **target;
                             const auto cancellation = stale.cancellation();
                             ASSERT_NE(cancellation.error_if(), nullptr);
                             EXPECT_EQ(cancellation.error_if()->code, job_errc::wrong_thread);
                             EXPECT_FALSE(stale.priority().has_value());
                             EXPECT_EQ(stale.try_scratch(), nullptr);
                             const auto access = stale.try_access(std::span<const memory_access>{});
                             ASSERT_NE(access.error_if(), nullptr);
                             EXPECT_EQ(access.error_if()->code, job_errc::wrong_thread);
                         })
                    .wait_result()
                    .has_value());
}

/// @brief Both successful and failed parents retain inline scalar storage through descendant joins.
class inline_parent_tests : public testing::TestWithParam<bool>
{
};

/// @brief A child may borrow a field of the parent's trivial payload after its body returns.
TEST_P(inline_parent_tests, inline_payload_address_survives_body_return_until_children_join)
{
    job_system pool{1};
    std::promise<int> result;
    auto observed = result.get_future();

    /// @brief Fits direct binding while owning a scalar borrowed by the attached child.
    struct parent_input
    {
        int value; ///< Must remain at the same address through descendant completion.
        bool fail; ///< Fail after child admission to exercise failure joins.
        std::promise<int>* result; ///< Test-owned observation survives the root join.
    };

    /// @brief Borrow the scalar, not an external copy of its value.
    struct child_input
    {
        int* value;                ///< Points into the still-retained parent callable's payload.
        std::promise<int>* result; ///< Publish only after the parent body has closed.
    };

    auto root = pool.dispatcher().run(
        "inline parent", parent_input{42, GetParam(), &result},
        [](job_context& context, parent_input& data) noexcept
        {
            auto admission = context
                                 .try_spawn("borrow", child_input{&data.value, data.result},
                                            [](job_context&, child_input& input)
                                            {
                                                input.result->set_value(*input.value);
                                            })
                                 .admission();
            if (!admission.has_value())
            {
                return admission;
            }

            return data.fail ? job_result::failure(job_failure{job_errc::callback_failed})
                             : job_result::success();
        });
    if (GetParam())
    {
        EXPECT_FALSE(root.wait_result().has_value());
    }
    else
    {
        EXPECT_TRUE(root.wait_result().has_value());
    }

    ASSERT_EQ(observed.wait_for(std::chrono::seconds{3}), std::future_status::ready);
    EXPECT_EQ(observed.get(), 42);
}

INSTANTIATE_TEST_SUITE_P(outcomes, inline_parent_tests, testing::Bool());

/// @brief Overaligned values retain proper alignment on the stable-storage fallback.
TEST(context_ownership_tests, overaligned_input_remains_aligned_inside_the_callback)
{
    /// @brief A deliberately large alignment excludes incidental callable inline storage.
    struct alignas(64) input
    {
        int value = 42; ///< Initialized owned scalar, independent of caller storage.
        std::array<std::byte, 60> padding{}; ///< Explicit full-line extent avoids implicit padding.
    };

    job_system pool{1};
    EXPECT_TRUE(pool.dispatcher()
                    .run("aligned", input{},
                         [](job_context&, input& data)
                         {
                             EXPECT_EQ(reinterpret_cast<std::uintptr_t>(&data) % alignof(input),
                                       0U);
                             EXPECT_EQ(data.value, 42);
                         })
                    .wait_result()
                    .has_value());
}
} // namespace atlas::jobs::tests
