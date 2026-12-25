/** @file @brief Dedicated render-thread execution and first-cause publication. */
#include "loop_state.hpp"

namespace atlas::render_host::detail
{
/// @brief Retain only the first worker failure. Discard payloads outside the lock in clear().
void coordinator::impl::fail(loop_phase phase, loop_errc code, std::uint64_t id) noexcept
{
    if (error.phase != loop_phase::pending)
    {
        return;
    }

    error = {phase, code, id};
    const std::lock_guard lock{mutex};
    stopping = true;
    counts.discarded += counts.queued;
    counts.queued = 0;
    if (id != 0)
    {
        ++counts.failed;
    }
}

/// @brief Consume frames in order until admission has closed and the FIFO is empty.
void coordinator::impl::consume(transport& frames) noexcept
{
    for (;;)
    {
        std::uint64_t id = 0;
        {
            std::unique_lock lock{mutex};
            wake.wait(lock,
                      [this]
                      {
                          return stopping || counts.queued != 0;
                      });
            if (counts.queued == 0)
            {
                return;
            }

            id = frames.take(head);
            head = (head + 1) % options.capacity;
            --counts.queued;
        }

        diagnostics::operation_measurement scope{destinations,
                                                 {"render_host.frame", "host.render"}};
        if (!frames.render())
        {
            scope.fail();
            fail(loop_phase::render, loop_errc::callback_failed, id);
            return;
        }

        const std::lock_guard lock{mutex};
        ++counts.completed;
    }
}

/// @brief Factory, frame bodies, drain, shutdown and graphics destruction stay on this thread.
void coordinator::impl::run(transport& frames) noexcept
{
    {
        diagnostics::operation_measurement scope{destinations,
                                                 {"render_host.initialize", "host.render"}};
        if (!frames.initialize())
        {
            scope.fail();
            fail(loop_phase::factory, loop_errc::missing_handler);
        }
    }

    if (error.phase == loop_phase::pending)
    {
        diagnostics::write(destinations, diagnostics::log_level::info, "render_host",
                           "Render coordinator initialized");
        consume(frames);
        {
            diagnostics::operation_measurement scope{destinations,
                                                     {"render_host.drain_graphics", "host.render"}};
            if (!frames.drain())
            {
                scope.fail();
                fail(loop_phase::drain, loop_errc::callback_failed);
            }
        }

        diagnostics::operation_measurement scope{destinations,
                                                 {"render_host.shutdown", "host.render"}};
        if (!frames.shutdown())
        {
            scope.fail();
            fail(loop_phase::shutdown, loop_errc::callback_failed);
        }
    }

    frames.clear();
    if (error.phase != loop_phase::pending)
    {
        diagnostics::write(destinations, diagnostics::log_level::error, "render_host",
                           "Render coordinator failed; accepted work drained or discarded");
    }

    diagnostics::write(destinations, diagnostics::log_level::info, "render_host",
                       "Render coordinator stopped");
    done.store(true, std::memory_order_release);
}
} // namespace atlas::render_host::detail
