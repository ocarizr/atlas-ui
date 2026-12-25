/** @file @brief Repeatable allocation churn probe. Timings are observations. */
#include <algorithm>
#include <array>
#include <atlas/memory/checked_resource.hpp>
#include <chrono>
#include <cstdio>
#include <memory>
#include <new>
#include <optional>
#include <string_view>
#include <utility>

namespace
{
constexpr std::size_t batch_size = 16; ///< Simultaneous live allocations per round.
constexpr std::size_t alignment = 64;  ///< Identical alignment for the baseline and resource.

/// @brief Pair each system allocation with the matching aligned deallocation.
struct system_release
{
    /// @brief Release one live slot on every exit path.
    void operator()(std::byte* pointer) const noexcept
    {
        ::operator delete(pointer, std::align_val_t{alignment});
    }
};

/// @brief Hold the system baseline's bytes until the entire batch ends.
using system_slot = std::unique_ptr<std::byte, system_release>;

/// @brief A checked allocation already remembers its resource and deallocation parameters.
using configured_slot = std::optional<atlas::memory::allocation>;

/// @brief Explicit sample dimensions keep allocation size separate from repetition count.
struct sample_options
{
    std::size_t bytes;  ///< Requested bytes per allocation.
    std::size_t rounds; ///< Number of complete allocate/free batches.
};

/// @brief Touch endpoints to validate usable storage without measuring full-buffer initialization.
template <class Slot, class Allocate>
atlas::result<double, const char*> sample(const Allocate& allocate, sample_options options)
{
    /// @brief Carry a timing or a static diagnostic without allocating on error.
    using outcome = atlas::result<double, const char*>;
    const auto [bytes, rounds] = options;
    std::size_t checksum{0};
    const auto start = std::chrono::steady_clock::now();
    for (std::size_t round = 0; round < rounds; ++round)
    {
        std::array<Slot, batch_size> batch{};
        for (auto& slot : batch)
        {
            auto* data = allocate(slot, bytes);
            if (!data)
            {
                return outcome::failure("Allocation refused");
            }

            data[0] = std::byte{17};
            data[bytes - 1] = std::byte{25};
            checksum +=
                std::to_integer<unsigned>(data[0]) + std::to_integer<unsigned>(data[bytes - 1]);
        }
    }

    const auto elapsed = std::chrono::steady_clock::now() - start;
    if (checksum != rounds * batch_size * 42)
    {
        return outcome::failure("Allocation probe checksum mismatch");
    }

    return outcome::success(std::chrono::duration<double, std::nano>{elapsed}.count() /
                            static_cast<double>(rounds * batch_size));
}

/// @brief Report the median after warmup only when every sample succeeds.
template <class Slot, class Allocate>
bool report(std::string_view name, const Allocate& allocate, bool smoke)
{
    for (const auto size :
         {std::size_t{64}, std::size_t{4096}, std::size_t{65536}, std::size_t{4} * 1024 * 1024})
    {
        std::array<double, 5> samples{};
        for (std::size_t index = 0; index <= samples.size(); ++index)
        {
            const auto rounds = index == 0 ? 2U : (smoke ? 1U : 64U);
            const auto timing = sample<Slot>(allocate, {.bytes = size, .rounds = rounds});
            if (const auto* error = timing.error_if())
            {
                std::fprintf(stderr, "%.*s, %zu bytes: %s\n", static_cast<int>(name.size()),
                             name.data(), size, *error);
                return false;
            }

            if (index != 0)
            {
                samples[index - 1] = *timing.value_if();
            }
        }

        std::sort(samples.begin(), samples.end());
        std::printf("%.*s,%zu,%.1f\n", static_cast<int>(name.size()), name.data(), size,
                    samples[2]);
    }

    return true;
}
} // namespace

/// @brief Compare checked system and configured allocations without changing global heaps.
int main(int argc, char** argv)
{
    const bool smoke = argc == 2 && std::string_view{argv[1]} == "--smoke";
    if (argc != 1 && !smoke)
    {
        return 2;
    }

    atlas::memory::checked_resource configured;
    const auto baseline = [](system_slot& slot, std::size_t bytes)
    {
        slot.reset(static_cast<std::byte*>(
            ::operator new(bytes, std::align_val_t{alignment}, std::nothrow)));
        return slot.get();
    };
    const auto checked = [&](configured_slot& slot, std::size_t bytes) -> std::byte*
    {
        auto attempt = configured.try_allocate(bytes, alignment);
        if (!attempt.has_value())
        {
            return nullptr;
        }

        return slot.emplace(std::move(*attempt.value_if())).bytes().data();
    };

    std::puts("backend,bytes,median_ns_per_allocation_and_free");
    return report<system_slot>("system", baseline, smoke) &&
                   report<configured_slot>(configured.backend_name(), checked, smoke)
               ? 0
               : 1;
}
