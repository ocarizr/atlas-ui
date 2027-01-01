/** @file @brief Separate input reservation from dispatch and sparse element capture. */
#include "../consumer_support/probe_resource.hpp"
#include "../presentation/census.hpp"
#include <atlas/input/input_system.hpp>
#include <atlas/ui/element_tree.hpp>
#include <optional>

namespace
{
using namespace atlas;
using namespace atlas::input;
using presentation::census;

/// @brief Capture 32 live roots at low slots or after retiring the first 992 slots.
bool capture(bool sparse)
{
    const auto memory = std::make_shared<benchmarks::probe_resource>();
    ui::element_snapshot retained;
    census setup;
    std::optional<census> window;
    {
        ui::element_tree tree{{1024}, memory};
        std::array<ui::element_handle, 1024> roots{};
        const auto count = sparse ? 1024U : 32U;
        for (unsigned i = 0; i < count; ++i)
        {
            roots[i] = tree.create();
        }

        for (unsigned i = 0; i < count - 32; ++i)
        {
            if (!tree.remove(roots[i]))
            {
                return false;
            }
        }

        const auto constructed = setup.close();
        const auto owner = memory->live.load();
        memory->reset();
        window.emplace();
        retained = tree.snapshot();
        const auto counts = window->close();
        if (tree.size() != 32 || retained.elements().size() != 32 ||
            retained.elements().front().target != roots[count - 32] ||
            retained.elements().front().target.index != count - 32 ||
            !presentation::within_budget("snapshot records", memory->peak - owner,
                                         retained.elements().size() * 480) ||
            !presentation::within_budget("snapshot owner", counts.peak, 512))
        {
            return false;
        }

        const auto alias = retained;
        if (alias.elements().data() != retained.elements().data())
        {
            return false;
        }

        std::cout << sparse << ',' << owner << ',' << constructed.live << ',' << counts.calls << ','
                  << counts.requested << ',' << counts.peak << ',' << counts.live << ','
                  << memory->peak - owner << ',' << window->elapsed;
    }
    std::cout << ',' << memory->live.load() << '\n';
    if (retained.elements().size() != 32 || !memory->live)
    {
        return false;
    }

    retained = {};
    return !memory->live && window->balanced() && setup.balanced();
}

/// @brief Count only deliveries, without allocating an observer log.
struct observer final : input_listener
{
    std::size_t events{}, actions{}; ///< Raw packets and mapped transitions.

    input_status on_input(const event&) noexcept override
    {
        ++events;
        return input_status::ok;
    } ///< Synchronous receipt.

    input_status on_action(const action_event&) noexcept override
    {
        ++actions;
        return input_status::ok;
    } ///< A key transition reached its configured mapping.
};

/// @brief Fill a fixed transport, recover via source reset and re-use the same mapper.
bool dispatch(input_system& mapper)
{
    event_queue queue;
    observer sink;
    const std::array map{binding{1, {device_kind::keyboard, 13}}};
    if (mapper.define_action({1, "confirm"}) != input_status::ok ||
        mapper.define_context({1, "ui", 0, true, activation_policy::allow_held, map}) !=
            input_status::ok)
    {
        return false;
    }

    census run;
    for (unsigned frame = 1; frame <= 3; ++frame)
    {
        event sample{event_kind::control_changed, {1, device_kind::keyboard}, 13};
        for (unsigned i = 0; i < 256; ++i)
        {
            sample.value.x = i % 2 == 0 ? 1.F : 0.F;
            if (!queue.try_push(sample))
            {
                return false;
            }
        }

        const bool overflow = frame == 2;
        if (overflow && queue.try_push(sample))
        {
            return false;
        }

        const auto batch = queue.drain();
        if (batch.overflow != overflow || batch.count != (overflow ? 1U : 256U) ||
            (overflow && batch.events.front().kind != event_kind::source_reset) ||
            mapper.dispatch(frame, frame, batch.values(), sink) != input_status::ok)
        {
            return false;
        }
    }

    const auto counts = run.close();
    std::cout << ',' << counts.calls << ',' << sink.events << ',' << sink.actions << ','
              << run.elapsed << '\n';
    return sink.events == 513 && sink.actions == 768 && !counts.calls && run.balanced();
}

/// @brief Owned storage includes the facade implementation in addition to the typed ranges.
bool input_case(input_limits limits)
{
    const auto bytes = input_system::storage_bytes(limits);
    if (!bytes)
    {
        return false;
    }

    auto borrowed = std::vector<std::byte>(bytes);
    input_system short_buffer{limits, std::span{borrowed}.first(bytes - 1)};
    if (short_buffer.status() != input_status::storage_unavailable)
    {
        return false;
    }

    census setup;
    {
        input_system mapper{limits};
        const auto counts = setup.close();
        std::cout << bytes << ',' << counts.calls << ',' << counts.requested << ',' << counts.live;
        if (mapper.status() != input_status::ok || counts.live < bytes || !dispatch(mapper))
        {
            return false;
        }
    }
    return setup.balanced();
}
} // namespace

/// @brief Compare bounded configurations under the same raw stream and visible element count.
int main()
{
    std::cout << "queue,batch\n"
              << sizeof(event_queue) << ',' << sizeof(event_batch)
              << "\nstorage,calls,requested,live,dispatch_calls,events,actions,us\n";
    if (!input_case({2, 2, 4, 2, 4}) || !input_case({}))
    {
        return 1;
    }

    std::cout << "sparse,owner_pmr,owner_cpp,calls,requested,peak,live,pmr_delta,us,retained_pmr\n";
    return capture(false) && capture(true) ? 0 : 1;
}
