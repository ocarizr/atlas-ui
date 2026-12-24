/** @file @brief Exclusive render-thread handler execution and original-failure propagation. */
#include "loop_state.hpp"
#include <atlas/diagnostics/instrumentation.hpp>

namespace atlas::render_host::detail
{
/// @brief Contain each legacy callback separately so a failed phase never skips teardown.
bool coordinator::impl::invoke(transport& frames, loop_phase phase)
{
    std::uint64_t id = 0;
    auto code = loop_errc::legacy_exception;
    try
    {
        switch (phase)
        {
            case loop_phase::factory:
            {
                const diagnostics::operation_scope scope{destinations,
                                                         {"render_host.initialize", "host.render"}};
                if (!frames.initialize())
                {
                    code = loop_errc::missing_handler;
                    throw std::runtime_error("render factory returned no handler");
                }

                break;
            }
            case loop_phase::render:
            {
                for (;;)
                {
                    {
                        std::unique_lock lock{mutex};
                        wake.wait(lock,
                                  [&]
                                  {
                                      return stopping || counts.queued != 0;
                                  });
                        if (counts.queued == 0)
                        {
                            return true;
                        }

                        id = frames.take(head);
                        head = (head + 1) % options.capacity;
                        --counts.queued;
                    }
                    const diagnostics::operation_scope scope{destinations,
                                                             {"render_host.frame", "host.render"}};
                    frames.render();

                    const std::lock_guard lock{mutex};
                    ++counts.completed;
                    id = 0;
                }
            }
            case loop_phase::drain:
            {
                const diagnostics::operation_scope scope{
                    destinations, {"render_host.drain_graphics", "host.render"}};
                frames.drain();
                break;
            }
            case loop_phase::shutdown:
            {
                const diagnostics::operation_scope scope{destinations,
                                                         {"render_host.shutdown", "host.render"}};
                frames.shutdown();
                break;
            }
            case loop_phase::pending:
                std::terminate();
        }

        return true;
    }
    catch (...)
    {
        if (!failure)
        {
            error = {phase, code, id};
            const std::lock_guard lock{mutex};
            failure = std::current_exception();
            stopping = true;
            counts.discarded += counts.queued;
            counts.queued = 0;
            if (id != 0)
            {
                ++counts.failed;
            }
        }

        return false;
    }
}

/// @brief Factory, frame bodies, drain, shutdown and graphics destruction stay on this thread.
void coordinator::impl::run(transport& frames) noexcept
{
    if (invoke(frames, loop_phase::factory))
    {
        diagnostics::write(destinations, diagnostics::log_level::info, "render_host",
                           "Render coordinator initialized");
        invoke(frames, loop_phase::render);
        invoke(frames, loop_phase::drain);
        invoke(frames, loop_phase::shutdown);
    }

    frames.clear();
    if (failure)
    {
        diagnostics::write(destinations, diagnostics::log_level::error, "render_host",
                           "Render coordinator failed; accepted work drained or discarded");
    }

    diagnostics::write(destinations, diagnostics::log_level::info, "render_host",
                       "Render coordinator stopped");
    done.store(true, std::memory_order_release);
}
} // namespace atlas::render_host::detail
