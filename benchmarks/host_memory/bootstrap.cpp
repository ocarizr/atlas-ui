/** @file @brief Application startup through worker shutdown. */
#include "../data_behavior/sample.hpp"
#include <atlas/application/entry_point.hpp>
#include <atlas/diagnostics/logging.hpp>

namespace atlas::application
{
/// @brief Each successful call starts a fresh two-worker scheduler and joins it before return.
bool startup(application_kind kind, bool accepted, std::string_view phase)
{
    char name[] = "host";
    char valid[] = "--smoke-test";
    char invalid[] = "--invalid";
    char* args[] = {name, accepted ? valid : invalid, nullptr};
    behavior::sample run;
    run.start();
    const auto status = run_application(kind, 2, args);
    return run.finish(phase, 1, {409600}) && status == (accepted ? 0 : 2) && run.balanced();
}

/// @brief Compare the bootstrap's default logger with a smaller idle queue.
bool idle_logger(std::size_t capacity)
{
    diagnostics::logging_options options;
    options.queue_capacity = capacity;
    behavior::sample idle;
    idle.start();
    {
        auto log = std::make_shared<diagnostics::logger>(options);
        if (!idle.finish("logger", capacity, {2048 + 96 * capacity}))
        {
            return false;
        }
    }
    return idle.balanced();
}
} // namespace atlas::application

/// @brief Compare first and repeated startup with refusal before job admission.
int main()
{
    using atlas::application::application_kind;
    return atlas::application::startup(application_kind::game, true, "first") &&
                   atlas::application::startup(application_kind::game, true, "repeat") &&
                   atlas::application::startup(application_kind::editor, true, "editor") &&
                   atlas::application::startup(application_kind::game, false, "usage") &&
                   atlas::application::idle_logger(4096) && atlas::application::idle_logger(64)
               ? 0
               : 1;
}
