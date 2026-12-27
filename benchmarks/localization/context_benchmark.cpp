/** @file @brief Change-driven localization latency and separate allocation-request observations. */

#include <atlas/localization/context.hpp>
#include <atlas/localization/validation.hpp>
#include <chrono>
#include <cstdio>
#include <iostream>

namespace atlas::localization::benchmarks
{
namespace
{
/// @brief Reproducible language/key tables contain engine-neutral synthetic labels.
definition make_table(unsigned keys)
{
    definition source;
    source.fallback = "en";
    for (const std::string tag : {"en", "pt", "de", "ar"})
    {
        language table;
        table.tag = tag;
        for (unsigned i = 0; i < keys; ++i)
        {
            message entry;
            entry.key = "key" + std::to_string(i);
            entry.text = tag + " translated label " + std::to_string(i);
            table.messages.push_back(std::move(entry));
        }

        source.languages.push_back(std::move(table));
    }

    return source;
}

/// @brief Use only caller-supplied scratch for full index preparation and a late rejection.
bool validates_catalog()
{
    auto data = make_table(1024);
    std::array<validation_slot, 1024> slots{};
    const auto valid = validate_catalog(data, slots);

    data.languages.back().messages.back().key = "unknown-translation-key";
    const auto rejected = validate_catalog(data, slots);
    const auto* error = rejected.error_if();
    return valid.has_value() && error && error->code == catalog_errc::unknown_key &&
           error->language_index == 3 && error->message_index == 1023;
}

/// @brief One owner context with pre-bound handles and no-op change listeners.
struct probe
{
    std::unique_ptr<context> source;     ///< Immutable indices persist across samples.
    std::vector<message_key> keys;       ///< Names resolve only during startup.
    std::vector<subscription> observers; ///< Retain all subscriptions.
    std::uint64_t notifications = 0;     ///< Scalar observer evidence.

    /// @brief Resolve the entire known schema before sampling.
    bool prepare(unsigned size)
    {
        auto created = context::create(make_table(size));
        if (!created.has_value())
        {
            return false;
        }

        source = std::move(*created.value_if());
        for (unsigned i = 0; i < size; ++i)
        {
            const auto key = source->key("key" + std::to_string(i));
            if (!key.has_value())
            {
                return false;
            }

            keys.push_back(*key.value_if());
        }

        for (unsigned i = 0; i < 32; ++i)
        {
            auto token = source->observe(
                [this](auto) noexcept
                {
                    ++notifications;
                    return true;
                });
            if (!token.has_value())
            {
                return false;
            }

            observers.push_back(std::move(*token.value_if()));
        }

        return true;
    }

    /// @brief Include publication, notification and owned resolution for every key.
    bool frame(unsigned iteration)
    {
        const bool portuguese = iteration % 2 == 0;
        const auto before = notifications;
        if (!source->select(portuguese ? "pt-BR" : "en-US").has_value() ||
            notifications - before != observers.size())
        {
            return false;
        }

        for (auto key : keys)
        {
            const auto resolved = source->resolve(key);
            const auto* text = resolved.value_if();
            if (!text || text->locale != (portuguese ? "pt" : "en") || text->text.empty())
            {
                return false;
            }
        }

        return true;
    }

    /// @brief Repeated no-op selections must not allocate publication buffers or deliver callbacks.
    bool idle()
    {
        const auto revision = source->revision();
        const auto tag = source->selected_language();
        const auto stats = source->publication_stats();
        const auto observed = notifications;
        if (!tag.has_value() || !stats.has_value() || !revision.has_value())
        {
            return false;
        }

        for (unsigned i = 0; i < 1000; ++i)
        {
            if (!source->select(*tag.value_if()).has_value())
            {
                return false;
            }
        }

        const auto current = source->revision();
        const auto after = source->publication_stats();
        return current.has_value() && after.has_value() &&
               *revision.value_if() == *current.value_if() &&
               after.value_if()->calls == stats.value_if()->calls && observed == notifications;
    }
};
} // namespace

/// @brief Means are observations without hardware-specific pass/fail thresholds.
int run(bool smoke)
{
    if (!validates_catalog())
    {
        std::fputs("Catalog validation failed its scratch or error contract.\n", stderr);
        return 1;
    }

    std::cout << "<localization_benchmark profiling_compiled=\""
              << diagnostics::instrumentation_enabled << "\">\n";
    for (unsigned keys : {16U, 1024U})
    {
        probe sample;
        if (!sample.prepare(keys))
        {
            return 1;
        }

        for (unsigned i = 0; i < 3; ++i)
        {
            if (!sample.frame(i))
            {
                return 1;
            }
        }

        const unsigned rounds = smoke ? 4 : 100;
        const auto start = std::chrono::steady_clock::now();
        for (unsigned i = 0; i < rounds; ++i)
        {
            if (!sample.frame(i + 3))
            {
                return 1;
            }
        }

        const double mean =
            std::chrono::duration<double, std::micro>{std::chrono::steady_clock::now() - start}
                .count() /
            rounds;
        const auto before = sample.source->publication_stats();
        if (!sample.frame(rounds + 3) || !sample.idle())
        {
            std::fputs("Invalid localization publication or no-op selection.\n", stderr);
            return 1;
        }

        const auto after = sample.source->publication_stats();
        if (!before.has_value() || !after.has_value())
        {
            return 1;
        }

        const auto calls = after.value_if()->calls - before.value_if()->calls;
        const auto bytes = after.value_if()->requested_bytes - before.value_if()->requested_bytes;
        if (calls != 2 || bytes == 0)
        {
            return 1;
        }

        std::cout << "  <case keys=\"" << keys << "\" languages=\"4\" subscribers=\"32\" mean_us=\""
                  << mean << "\" publication_calls=\"" << calls
                  << "\" publication_requested_bytes=\"" << bytes << "\"/>\n";
    }

    std::cout << "</localization_benchmark>\n";
    return 0;
}
} // namespace atlas::localization::benchmarks

/// @brief Run the measured workload or its bounded correctness smoke.
int main(int argc, char** argv)
{
    if (argc > 2 || (argc == 2 && std::string_view{argv[1]} != "--smoke"))
    {
        std::fputs("expected --smoke or no arguments\n", stderr);
        return 1;
    }

    return atlas::localization::benchmarks::run(argc == 2);
}
