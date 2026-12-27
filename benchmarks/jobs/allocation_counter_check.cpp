/**
 * @file
 * @brief Sanity checks for the benchmark replacement allocation entry points.
 */

#include "allocation_counter.hpp"

#include <memory>
#include <new>

namespace atlas::jobs::workloads
{
/// Exercise the public allocation operators independently of their replacements.
bool verify_allocation_counter() noexcept
{
    begin_allocation_counting();
    bool aligned = false;
    {
        const auto release = [](void* value)
        {
            ::operator delete(value);
        };
        const auto release_array = [](void* value)
        {
            ::operator delete[](value);
        };
        const auto release_aligned = [](void* value)
        {
            ::operator delete(value, std::align_val_t{64});
        };
        std::unique_ptr<void, decltype(release)> ordinary{::operator new(17, std::nothrow),
                                                          release};
        std::unique_ptr<void, decltype(release_array)> array{::operator new[](19, std::nothrow),
                                                             release_array};
        const auto release_wide = [](void* value)
        {
            ::operator delete[](value, std::align_val_t{64});
        };
        std::unique_ptr<void, decltype(release_wide)> wide{
            ::operator new[](64, std::align_val_t{64}, std::nothrow), release_wide};
        std::unique_ptr<void, decltype(release_aligned)> optional{
            ::operator new(64, std::align_val_t{64}, std::nothrow), release_aligned};
        aligned = ordinary && array && wide && optional &&
                  reinterpret_cast<std::uintptr_t>(wide.get()) % 64 == 0 &&
                  reinterpret_cast<std::uintptr_t>(optional.get()) % 64 == 0;
    }
    const auto result = end_allocation_counting();
    return aligned && result.calls == 4 && result.requested_bytes == 164;
}
} // namespace atlas::jobs::workloads
