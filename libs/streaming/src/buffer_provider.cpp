/** @file @brief Preallocate the payload before invoking the standard container allocator. */
#include <atlas/streaming/buffer_provider.hpp>

namespace atlas::streaming
{
namespace
{
/// @brief Serve one exact payload from checked storage and leave iterator metadata to the CRT.
class prepared_storage final : public std::pmr::memory_resource
{
  public:
    prepared_storage(std::shared_ptr<void> data, std::size_t extent) noexcept
        : data_{std::move(data)}, extent_{extent}
    {
    } ///< Retain storage through vector destruction.

  private:
    /// @brief Serve the exact preflighted payload once and route metadata to the CRT.
    void* do_allocate(std::size_t bytes, std::size_t alignment) override
    {
        if (!claimed_ && data_ && bytes == extent_ && alignment == 1)
        {
            claimed_ = true;
            return data_.get();
        }

        return std::pmr::new_delete_resource()->allocate(bytes, alignment);
    }

    /// @brief Keep payload ownership with the lease and release auxiliary allocations here.
    void do_deallocate(void* data, std::size_t bytes, std::size_t alignment) noexcept override
    {
        if (data != data_.get())
        {
            std::pmr::new_delete_resource()->deallocate(data, bytes, alignment);
        }
    }

    /// @brief Disallow cross-resource deallocation.
    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override
    {
        return this == &other;
    }

    std::shared_ptr<void> data_; ///< Exactly one retained payload.
    std::size_t extent_;         ///< Prevalidated size in bytes.
    bool claimed_{};             ///< A later allocation must never alias the original vector.
};
} // namespace

/// @brief Acquire and retain the checked payload before creating a container.
std::shared_ptr<std::pmr::memory_resource> buffer_provider::prepare(std::size_t extent) const
{
    if (!extent)
    {
        return std::make_shared<prepared_storage>(nullptr, 0);
    }

    auto* data = owner_ ? acquire_(owner_.get(), extent)
                        : ::operator new(extent, std::align_val_t{alignment}, std::nothrow);
    if (!data)
    {
        return {};
    }

    std::shared_ptr<void> block{data,
                                [owner = owner_, release = release_, extent](void* pointer) noexcept
                                {
                                    if (owner)
                                    {
                                        release(owner.get(), extent, pointer);
                                    }
                                    else
                                    {
                                        ::operator delete(pointer, std::align_val_t{alignment});
                                    }
                                }};
    return std::make_shared<prepared_storage>(std::move(block), extent);
}
} // namespace atlas::streaming
