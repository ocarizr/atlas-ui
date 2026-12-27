/** @file @brief Preserve the primary failure across rollback, reporting and deferred export. */
#include "allocation_counter.hpp"
#include <atlas/diagnostics/emergency.hpp>
#include <atlas/diagnostics/profiling.hpp>
#include <atlas/memory/reservation.hpp>
#include <gtest/gtest.h>
#include <new>
#include <sstream>

namespace atlas::memory::tests
{
namespace
{
/// @brief Reserve both resources before publishing anything. Return the original error unchanged.
result<void, reservation_error> publish(reservation_buffer& scratch, reservation_buffer& output,
                                        diagnostics::emergency_log& log) noexcept
{
    /// @brief Preserve the request's typed failure at the application boundary.
    using outcome = result<void, reservation_error>;
    const auto refuse = [&](reservation_error error) noexcept
    {
        (void)log.report(
            {static_cast<std::uint32_t>(error.code), error.requested_bytes, error.alignment});
        return outcome::failure(error);
    };
    auto temporary = scratch.try_reserve(8, 1);
    if (const auto* error = temporary.error_if())
    {
        return refuse(*error);
    }

    auto destination = output.try_reserve(64, 8);
    if (const auto* error = destination.error_if())
    {
        return refuse(*error);
    }

    destination.value_if()->bytes().front() = std::byte{42};
    return outcome::success();
}

/// @brief Force observable sink refusal without throwing or invoking the ordinary logger.
struct refusing_output final : diagnostics::emergency_output
{
    diagnostics::memory_failure received{}; ///< Exact cause received by the sink.

    /// @brief Save a copy before refusing delivery.
    bool write(diagnostics::memory_failure failure) noexcept override
    {
        received = failure;
        return false;
    }
};
} // namespace

/// @brief Account for requested sizes even when the runtime supplies padding or a minimum size.
TEST(memory_failure_tests, counts_each_global_request_once_across_allocation_families)
{
    jobs::workloads::begin_allocation_counting();
    auto* empty = ::operator new(0);
    auto* array = ::operator new[](31);
    auto* optional = ::operator new(9, std::nothrow);
    constexpr auto alignment = std::align_val_t{128};
    auto* wide = ::operator new[](128, alignment);
    auto* aligned = ::operator new(128, alignment, std::nothrow);
    const auto counts = jobs::workloads::end_allocation_counting();
    EXPECT_NE(empty, nullptr);
    EXPECT_NE(optional, nullptr);
    EXPECT_NE(aligned, nullptr);
    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(wide) % 128, 0U);
    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(aligned) % 128, 0U);
    ::operator delete(empty);
    ::operator delete[](array);
    ::operator delete(optional);
    ::operator delete[](wide, alignment);
    ::operator delete(aligned, alignment);
    EXPECT_EQ(counts.calls, 5U);
    EXPECT_EQ(counts.requested_bytes, 296U);
}

/// @brief Count only the operation and its diagnostic handling, outside GoogleTest assertions.
TEST(memory_failure_tests, rolls_back_and_reports_without_allocating_or_replacing_the_cause)
{
    ASSERT_TRUE(jobs::workloads::verify_allocation_counter());
    std::byte scratch_bytes[8]{};
    alignas(8) std::byte output_bytes[63]{};
    reservation_buffer scratch{scratch_bytes}, output{output_bytes};
    diagnostics::memory_failure records[1]{};
    diagnostics::emergency_log log{records};
    refusing_output sink;
    jobs::workloads::begin_allocation_counting();
    const auto first = publish(scratch, output, log);
    const auto full = publish(scratch, output, log);
    const bool delivered = log.drain(sink);
    log.shutdown();
    const auto closed = publish(scratch, output, log);
    const auto counts = jobs::workloads::end_allocation_counting();
    EXPECT_EQ(counts.calls, 0U);
    EXPECT_FALSE(delivered);
    EXPECT_EQ(log.statistics().sink_failures, 1U);
    EXPECT_EQ(log.statistics().dropped, 2U);
    for (const auto* result : {&first, &full, &closed})
    {
        const auto* error = result->error_if();
        ASSERT_NE(error, nullptr);
        EXPECT_EQ(error->code, reservation_errc::exhausted);
        EXPECT_EQ(error->requested_bytes, 64U);
        EXPECT_EQ(error->alignment, 8U);
        EXPECT_EQ(static_cast<std::uint32_t>(error->code), sink.received.code);
        EXPECT_EQ(error->requested_bytes, sink.received.requested_bytes);
        EXPECT_EQ(error->alignment, sink.received.alignment);
    }

    EXPECT_EQ(output_bytes[0], std::byte{});
    EXPECT_EQ(output.reserved_bytes(), 0U);
    EXPECT_EQ(scratch.reserved_bytes(), 0U);
}

/// @brief A refusal at the first boundary cannot publish output, even without diagnostics.
TEST(memory_failure_tests, retries_after_scratch_contention_with_reporting_disabled)
{
    std::byte scratch_bytes[8]{};
    alignas(8) std::byte output_bytes[64]{};
    reservation_buffer scratch{scratch_bytes}, output{output_bytes};
    diagnostics::emergency_log disabled;
    {
        auto held = scratch.try_reserve(8, 1);
        ASSERT_TRUE(held.has_value());
        const auto attempt = publish(scratch, output, disabled);
        ASSERT_NE(attempt.error_if(), nullptr);
        EXPECT_EQ(attempt.error_if()->code, reservation_errc::busy);
        EXPECT_EQ(disabled.statistics().dropped, 1U);
        EXPECT_EQ(output_bytes[0], std::byte{});
        EXPECT_EQ(output.reserved_bytes(), 0U);
        EXPECT_EQ(scratch.reserved_bytes(), 8U);
    }
    EXPECT_TRUE(publish(scratch, output, disabled).has_value());
    EXPECT_EQ(output_bytes[0], std::byte{42});
    EXPECT_EQ(output.reserved_bytes(), 0U);
    EXPECT_EQ(scratch.reserved_bytes(), 0U);
    EXPECT_EQ(disabled.statistics().dropped, 1U);
}

/// @brief Only after recovery may a coordinator forward the record to an allocating profiler.
TEST(memory_failure_tests, defers_profiling_and_counts_rejected_events)
{
    /// @brief Forward copies to a deliberately bounded capture.
    struct trace_output final : diagnostics::emergency_output
    {
        diagnostics::profiler capture{{.max_events = 1}}; ///< Deliberately saturate the capture.

        /// @brief Report refused bytes as a counter.
        bool write(diagnostics::memory_failure failure) noexcept override
        {
            return capture.counter("refused_bytes", "memory",
                                   static_cast<double>(failure.requested_bytes));
        }
    };

    trace_output trace;
    diagnostics::memory_failure records[2]{};
    diagnostics::emergency_log log{records};
    std::byte data[8]{};
    reservation_buffer scratch{data}, empty{{}};
    ASSERT_FALSE(publish(scratch, empty, log).has_value());
    ASSERT_FALSE(publish(scratch, empty, log).has_value());
    EXPECT_EQ(trace.capture.statistics().recorded, 0U);
    EXPECT_FALSE(log.drain(trace));
    EXPECT_EQ(log.statistics().sink_failures, 1U);
    EXPECT_EQ(trace.capture.statistics().dropped, 1U);
    std::ostringstream stream;
    EXPECT_TRUE(trace.capture.write_chrome_trace(stream));
    EXPECT_NE(stream.str().find("refused_bytes"), std::string::npos);
    EXPECT_NE(stream.str().find("\"value\":64"), std::string::npos);
}
} // namespace atlas::memory::tests
