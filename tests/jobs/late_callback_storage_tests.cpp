/** @file @brief Late registrations with compact source identity and optional delivery metadata. */
#include "job_system_fixture.hpp"

namespace atlas::jobs::tests
{
/// @brief Outcomes whose already-completed sources still admit origin-affine notifications.
class late_callback_storage_tests : public testing::TestWithParam<job_status>
{
};

/// @brief No creation opt-in is needed, including callbacks on callbacks and teardown observation.
TEST_P(late_callback_storage_tests, repeated_late_registration_preserves_source_and_affinity)
{
    task_handle source, notice, chained_notice;
    const auto expected = GetParam();
    const auto origin = std::this_thread::get_id();
    std::size_t calls = 0;
    {
        job_system runtime{2};
        auto jobs = runtime.dispatcher();
        std::stop_source stop;
        if (expected == job_status::cancelled)
        {
            stop.request_stop();
        }

        source = jobs.with_options({job_priority::normal, stop.get_token()})
                     .run("source", expected,
                          [](job_context&, job_status& outcome)
                          {
                              if (outcome == job_status::failed)
                              {
                                  throw std::runtime_error{"expected source failure"};
                              }
                          });
        if (expected == job_status::succeeded)
        {
            EXPECT_NO_THROW(source.wait());
        }
        else
        {
            EXPECT_THROW(source.wait(), job_error);
        }

        /// @brief Origin-owned observation data retained until every notification joins.
        struct input
        {
            std::size_t* calls;     ///< Origin-owned count, valid through every notification join.
            std::thread::id origin; ///< Expected callback execution thread.
            job_status expected;    ///< Source result must remain unchanged by delivery.
        };

        const auto observe = [](job_context&, const task_handle& result, input& data)
        {
            EXPECT_EQ(std::this_thread::get_id(), data.origin);
            EXPECT_EQ(result.status(), data.expected);
            ++*data.calls;
        };
        notice =
            jobs.callbacks().on_complete(source, "late", input{&calls, origin, expected}, observe);
        notice.wait();
        auto second =
            jobs.callbacks().on_complete(source, "later", input{&calls, origin, expected}, observe);
        second.wait();
        chained_notice = jobs.callbacks().on_complete(
            notice, "notification source", input{&calls, origin, job_status::succeeded}, observe);
        chained_notice.wait();
        EXPECT_EQ(source.status(), expected);
        EXPECT_EQ(runtime.statistics().submitted, 4U);
    }
    EXPECT_EQ(calls, 3U);
    EXPECT_EQ(source.name(), "source");
    EXPECT_EQ(source.status(), expected);
    EXPECT_NO_THROW(notice.wait());
    EXPECT_NO_THROW(chained_notice.wait());
}

INSTANTIATE_TEST_SUITE_P(outcomes, late_callback_storage_tests,
                         testing::Values(job_status::succeeded, job_status::failed,
                                         job_status::cancelled),
                         [](const testing::TestParamInfo<job_status>& info)
                         {
                             return info.param == job_status::succeeded ? "success"
                                    : info.param == job_status::failed  ? "failure"
                                                                        : "cancelled";
                         });
} // namespace atlas::jobs::tests
