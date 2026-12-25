/** @file
 * @brief Recoverable allocation for bounded payloads. */
#pragma once
#include <concepts>
#include <memory>
#include <memory_resource>

namespace atlas::streaming
{
/// @brief Shared thread-safe allocator that reports payload refusal with a null pointer.
class buffer_provider
{
  public:
    buffer_provider() noexcept = default; ///< Use aligned nonthrowing system allocation.

    buffer_provider(std::nullptr_t) noexcept
    {
    } ///< Select the default provider.

    /// @brief Retain the provider across asynchronous delivery and retained payloads.
    template <class Resource>
        requires requires(Resource& resource, std::size_t size, void* data) {
            { resource.try_acquire(size, size) } noexcept -> std::same_as<void*>;
            { resource.release(data, size, size) } noexcept -> std::same_as<void>;
        }
    buffer_provider(std::shared_ptr<Resource> resource) noexcept : owner_{std::move(resource)}
    {
        acquire_ = [](void* owner, std::size_t bytes) noexcept
        {
            return static_cast<Resource*>(owner)->try_acquire(bytes, alignment);
        };
        release_ = [](void* owner, std::size_t bytes, void* data) noexcept
        {
            static_cast<Resource*>(owner)->release(data, bytes, alignment);
        };
    }

    /// @brief Prepare one fixed-size byte vector. Null indicates refusal before construction.
    [[nodiscard]] std::shared_ptr<std::pmr::memory_resource> prepare(std::size_t extent) const;

  private:
    static constexpr std::size_t alignment = 64;             ///< Match the streaming copy grain.
    std::shared_ptr<void> owner_;                            ///< Empty selects the system provider.
    void* (*acquire_)(void*, std::size_t) noexcept {};       ///< Nullable allocation request.
    void (*release_)(void*, std::size_t, void*) noexcept {}; ///< Matching release.
};
} // namespace atlas::streaming
