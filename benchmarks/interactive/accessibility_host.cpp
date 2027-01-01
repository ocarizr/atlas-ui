/** @file @brief Measure immutable publications, queued actions and native notification storage. */
#include "../presentation/census.hpp"
#include <array>
#include <atlas/accessibility_host/adapter.hpp>
#include <optional>
#include <thread>

namespace
{
using namespace atlas;
using namespace atlas::accessibility;
using presentation::census;

/// @brief Fixed-length names and distinct generation-safe controls.
std::vector<node> controls(std::size_t count)
{
    auto values = std::vector<node>(count);
    std::uint32_t index{};
    for (auto& value : values)
    {
        value.id = {++index, 1, 1};
        value.kind = role::button;
        value.name.assign(48, 'a');
        value.invoke = true;
        value.bounds = {0, 0, 20, 20};
    }

    return values;
}

/// @brief Saturate admission, reject malformed publication and revalidate pending actions.
bool publish(std::size_t count)
{
    census setup;
    std::optional<census> versions;
    std::shared_ptr<const snapshot> held;
    {
        auto created = channel::create({count, count * 48, count});
        const auto fixed = setup.close();
        if (!created.has_value())
        {
            return false;
        }

        auto& source = **created.value_if();
        versions.emplace();
        if (!source.publish(controls(count)).has_value())
        {
            return false;
        }

        held = source.read();
        if (!held || held->nodes().size() != count)
        {
            return false;
        }

        for (const auto& value : held->nodes())
        {
            if (!source.request({value.id, action::invoke}))
            {
                return false;
            }
        }

        const request first{held->nodes().front().id, action::invoke};
        if (source.request(first))
        {
            return false;
        }

        {
            auto invalid = controls(count);
            invalid.front().name.push_back('x');
            const auto denied = source.publish(std::move(invalid));
            if (!denied.error_if() || *denied.error_if() != channel_error::text_limit ||
                source.read() != held)
            {
                return false;
            }
        }
        auto next = controls(count);
        ++next.front().id.generation;
        if (!source.publish(std::move(next)).has_value())
        {
            return false;
        }

        const auto both = versions->close();
        if (!presentation::within_budget("semantic versions", both.peak, count * 736))
        {
            return false;
        }

        census drain;
        {
            const auto actions = source.take_requests();
            const auto batch = drain.close();
            if (!actions.has_value() || actions.value_if()->size() != count - 1 ||
                actions.value_if()->front().target != held->nodes()[1].id)
            {
                return false;
            }

            std::cout << count << ',' << fixed.live << ',' << both.calls << ',' << both.requested
                      << ',' << both.peak << ',' << both.live << ',' << batch.live << ','
                      << versions->elapsed << '\n';
        }
        const request valid{held->nodes()[1].id, action::invoke};
        if (!drain.balanced() || !source.request(valid) || !source.close().has_value() ||
            source.read() || source.request(valid))
        {
            return false;
        }
    }
    if (held->nodes().front().name.size() != 48)
    {
        return false;
    }

    held.reset();
    return versions->balanced() && setup.balanced();
}

/// @brief Notify the same publication, an equal replacement and a single changed name.
bool notifications(accessibility_host::adapter& host, channel& source)
{
    using accessibility_host::adapter_status;
    if (host.status() != adapter_status::ready || !host.coordinates().has_value())
    {
        return false;
    }

    std::cout << "step,calls,requested,peak,live,us\n";
    for (unsigned step = 0; step < 4; ++step)
    {
        if (step != 1)
        {
            auto values = controls(128);
            if (step == 3)
            {
                values.back().name.front() = 'b';
            }

            if (!source.publish(std::move(values)).has_value())
            {
                return false;
            }
        }

        census notify;
        const auto status = host.notify();
        const auto counts = notify.close();
        std::cout << step << ',' << counts.calls << ',' << counts.requested << ',' << counts.peak
                  << ',' << counts.live << ',' << notify.elapsed << '\n';
        // Only changed publications can hand provider references to external UIA clients.
        if (status != adapter_status::ready || (step == 1 && counts.calls) ||
            ((step == 1 || step == 2) && !notify.balanced()) ||
            (step >= 2 && !presentation::within_budget("notification diff", counts.peak, 9216)))
        {
            return false;
        }
    }

    return true;
}

/// @brief Native references may outlive disconnection. Track each allocation cohort independently.
struct lifetime
{
    std::size_t source{}, attachment{}; ///< Generation IDs for the channel and native attachment.
};

/// @brief Hidden owner, no synthetic OS input or graphics surface. Disconnect before detach.
bool native(bool notify, lifetime& ids)
{
    using namespace jobs_diagnostics::benchmarks;
    ids.source = begin_memory_census();
    auto source = std::make_shared<channel>();
    pause_memory_census();
    const auto reserved = read_memory_census(ids.source);
    std::weak_ptr<const snapshot> published;
    census creation;
    {
        window::window owner{{"Audit", 320, 240, false}};
        const auto created = creation.close();
        if (!owner.valid())
        {
            return false;
        }

        owner.poll_events();
        census idle;
        for (unsigned i = 0; i < 16; ++i)
        {
            owner.poll_events();
            if (!owner.take_input().has_value())
            {
                return false;
            }
        }

        const auto polls = idle.close();
        ids.attachment = begin_memory_census();
        accessibility_host::adapter host{owner, source};
        pause_memory_census();
        const auto attached = read_memory_census(ids.attachment);
        std::cout << "window_calls,window_peak,window_live,idle_calls,adapter_calls,adapter_peak,"
                     "adapter_live\n"
                  << created.calls << ',' << created.peak << ',' << created.live << ','
                  << polls.calls << ',' << attached.calls << ',' << attached.peak << ','
                  << attached.live << '\n';
        const auto ok = notify ? notifications(host, *source)
                               : host.status() == accessibility_host::adapter_status::ready;
        published = source->read();
        if (!source->close().has_value() || !ok || !idle.balanced() ||
            !presentation::within_budget("window creation", created.peak,
                                         sizeof(input::event_queue) + 2048) ||
            !presentation::within_budget("provider attachment", attached.peak, 512))
        {
            return false;
        }
    }
    source.reset();
    const auto detached = read_memory_census(ids.attachment);
    std::cout << "notify,detached,channel_setup,channel_remaining,snapshot_alive\n"
              << notify << ',' << detached.live << ',' << reserved.live << ','
              << read_memory_census(ids.source).live << ',' << !published.expired() << '\n';
    return ids.source && ids.attachment && published.expired() && creation.balanced();
}

/// @brief Compare detach against joined owner shutdown without guessing native release timing.
bool native_cases()
{
    if (!accessibility_host::available())
    {
        return true;
    }

    std::array<lifetime, 3> ids{};
    bool passed = false;
    std::thread owner{[&]
                      {
                          passed =
                              native(false, ids[0]) && native(true, ids[1]) && native(true, ids[2]);
                      }};
    owner.join();
    std::cout << "after_join_adapter,after_join_channel\n";
    for (const auto& sample : ids)
    {
        using jobs_diagnostics::benchmarks::read_memory_census;
        std::cout << read_memory_census(sample.attachment).live << ','
                  << read_memory_census(sample.source).live << '\n';
    }

    return passed;
}
} // namespace

/// @brief Portable channel measurements run even without the native backend.
int main()
{
    std::cout << "nodes,setup,calls,requested,peak,two_versions,drained,us\n";
    return publish(16) && publish(256) && native_cases() ? 0 : 1;
}
