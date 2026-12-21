/** @file @brief Exclusive render-thread handler execution and original-failure propagation. */
#include "loop_state.hpp"

namespace atlas::render_host::detail
{
/// @brief Factory, frame bodies, shutdown and graphics destruction all remain on this thread.
void coordinator::impl::run(transport& frames) noexcept
{
    try
    {
        {
            const diagnostics::operation_scope scope{destinations,
                                                     {"render_host.initialize", "host.render"}};
            if (!frames.initialize())
            {
                throw std::runtime_error("render factory returned no handler");
            }
        }
        diagnostics::write(destinations, diagnostics::log_level::info, "render_host",
                           "Render coordinator initialized");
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
                    break;
                }

                frames.take(head);
                head = (head + 1) % options.capacity;
                --counts.queued;
            }
            const diagnostics::operation_scope scope{destinations,
                                                     {"render_host.frame", "host.render"}};
            try
            {
                frames.render();
            }
            catch (...)
            {
                const std::lock_guard lock{mutex};
                ++counts.failed;
                throw;
            }

            const std::lock_guard lock{mutex};
            ++counts.completed;
        }

        {
            const diagnostics::operation_scope scope{destinations,
                                                     {"render_host.shutdown", "host.render"}};
            frames.shutdown();
            frames.clear();
        }
    }
    catch (...)
    {
        {
            const std::lock_guard lock{mutex};
            failure = std::current_exception();
            stopping = true;
            counts.discarded += counts.queued;
            counts.queued = 0;
        }
        frames.clear();
        diagnostics::write(destinations, diagnostics::log_level::error, "render_host",
                           "Render coordinator failed; accepted work drained or discarded");
    }

    diagnostics::write(destinations, diagnostics::log_level::info, "render_host",
                       "Render coordinator stopped");
    done.store(true, std::memory_order_release);
}
} // namespace atlas::render_host::detail
