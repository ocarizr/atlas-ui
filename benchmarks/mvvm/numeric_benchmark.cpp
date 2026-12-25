/** @file @brief Descriptive slot/name lookup and numeric-notification workload without timing
 * gates. */
#include "allocation_census.hpp"
#include <atlas/mvvm/view_model.hpp>
#include <chrono>

#include <cstdio>

namespace atlas::mvvm::benchmarks
{
/// @brief Collection workload shares the benchmark executable and verification entry point.
result<void, const char*> collection_probe(bool verify);
} // namespace atlas::mvvm::benchmarks

namespace
{
/// @brief Shared subscriber counts actual event-driven delivery, not polling iterations.
class counter final : public atlas::mvvm::observer
{
  public:
    std::size_t calls = 0; ///< Completed observer notifications.

    /// @brief Count delivered notifications without adding heavy work.
    bool on_notify(const atlas::mvvm::notification&, atlas::mvvm::view_model&) override
    {
        ++calls;
        return true;
    }

    ///< Lightweight owner callback, excluding arbitrary application work.
};

/// @brief Measure caller-thread elapsed nanoseconds without asserting hardware-specific budgets.
template <class Work> double elapsed(Work work)
{
    const auto start = std::chrono::steady_clock::now();
    work();
    return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start)
        .count();
}

/// @brief Preserve the outcome of both lookup strategies for validation.
struct read_metrics
{
    std::int64_t checksum = 0; ///< Accumulated values across both measurement runs.
    bool valid = true;         ///< False if a lookup failed to resolve a measured field.
};

/// @brief Measure only the selected lookup strategy, retaining a checksum.
template <class Lookup>
double measured_read(const atlas::mvvm::view_model& model, unsigned reads, read_metrics& metrics,
                     Lookup lookup)
{
    return elapsed(
               [&]
               {
                   for (unsigned i = 0; i < reads; ++i)
                   {
                       const auto current = model.integer(lookup());
                       if (!current)
                       {
                           metrics.valid = false;
                           return;
                       }

                       metrics.checksum += *current;
                   }
               }) /
           reads;
}

/// @brief Run the measured workload separately from command-line/error handling.
atlas::result<void, const char*> probe(bool verify)
{
    using namespace atlas::mvvm;
    definition source{"numeric_probe"};
    for (unsigned i = 0; i < 64; ++i)
    {
        source.fields.push_back({"field_" + std::to_string(i), std::int64_t{0}});
    }

    const auto compiled = try_compile(source);
    if (const auto* error = compiled.error_if())
    {
        return atlas::result<void, const char*>::failure(error->message);
    }

    const auto& schema = *compiled.value_if();
    auto memory = std::make_shared<benchmarks::allocation_census>();
    const auto frames = verify ? 8U : 2000U;
    const auto reads = verify ? 1000U : 200000U;
    double slot_ns = 0, name_ns = 0, dispatch_ns = 0;
    std::size_t extra_allocations = 0, callbacks = 0;
    read_metrics metrics;
    {
        view_model model{
            schema,
            {.max_commands = 64, .max_arguments = 64, .max_subscriptions = 64, .max_callbacks = 64},
            memory};
        std::vector<field_handle> slots;
        slots.reserve(64);
        auto listener = std::make_shared<counter>();
        for (const auto& field : source.fields)
        {
            slots.push_back(schema.field(field.name));
            model.subscribe(slots.back(), listener);
        }

        const auto setup_allocations = memory->allocations;
        slot_ns = measured_read(model, reads, metrics,
                                [&]
                                {
                                    return slots.front();
                                });
        name_ns = measured_read(model, reads, metrics,
                                [&]
                                {
                                    return schema.field("field_0");
                                });
        dispatch_ns = elapsed(
                          [&]
                          {
                              for (std::uint64_t frame = 1; frame <= frames; ++frame)
                              {
                                  model.begin_frame(frame);
                                  for (const auto slot : slots)
                                  {
                                      model.set(slot, static_cast<std::int64_t>(frame));
                                  }

                                  model.flush();
                              }
                          }) /
                      (frames * 64.0);
        callbacks = listener->calls;
        extra_allocations = memory->allocations - setup_allocations;
        if (!metrics.valid || callbacks != frames * std::size_t{64} ||
            model.integer(slots.front()) != frames || extra_allocations)
        {
            return atlas::result<void, const char*>::failure("MVVM numeric probe invariant failed");
        }
    }
    if (memory->live_bytes)
    {
        return atlas::result<void, const char*>::failure("MVVM numeric probe leaked PMR storage");
    }

    if (std::printf("{\"slot_read_ns\":%.9g,\"named_read_ns\":%.9g,\"update_notify_ns\":%.9g,"
                    "\"pmr_peak_bytes\":%zu,\"pmr_allocations_after_setup\":%zu,"
                    "\"callbacks\":%zu,\"checksum\":%lld}\n",
                    slot_ns, name_ns, dispatch_ns, memory->peak_bytes, extra_allocations, callbacks,
                    static_cast<long long>(metrics.checksum)) < 0)
    {
        return atlas::result<void, const char*>::failure("cannot write MVVM numeric report");
    }

    return atlas::result<void, const char*>::success();
}
} // namespace

/// @brief Emit descriptive JSON; verification checks semantics and allocation counts.
int main(int argc, char** argv)
{
    const bool verify = argc == 2 && std::string_view{argv[1]} == "--verify";
    if (argc > 1 && !verify)
    {
        std::fputs("expected --verify or no arguments\n", stderr);
        return 1;
    }

    for (const auto run : {probe, atlas::mvvm::benchmarks::collection_probe})
    {
        const auto result = run(verify);
        if (const auto* message = result.error_if())
        {
            std::fprintf(stderr, "%s\n", *message);
            return 1;
        }
    }

    return std::fflush(stdout) == 0 ? 0 : 1;
}
