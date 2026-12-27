/** @file @brief Isolated WARP resource fixtures and deterministic GPU queue gates. */
#pragma once
#include "native_device.hpp"
#include <atlas/renderer/resources.hpp>
#include <gtest/gtest.h>

namespace atlas::renderer::tests
{
/// @brief Fresh allocator/registry per case, with validation checked after GPU completion.
class resource_test : public ::testing::Test
{
  protected:
    device graphics{{adapter_preference::software}}; ///< Native WARP coordinator.
    resource_store resources{
        graphics,
        {4, 2, 2, 1024ULL * 1024, 4096}}; ///< Small bounded pools expose exhaustion paths.

    void TearDown() override
    {
        ASSERT_TRUE(graphics.try_wait_idle().has_value());
        ASSERT_TRUE(resources.try_collect().has_value());
        const auto errors = graphics.try_debug_error_count();
        ASSERT_TRUE(errors.has_value());
        EXPECT_EQ(*errors.value_if(), 0U);
    } ///< Drain before validation inspection.
};

/// @brief Hold the queue without sleeps; destruction unblocks it even after failed assertions.
class gpu_gate
{
  public:
    /// @brief Hold the GPU queue behind an independently CPU-signaled test fence.
    explicit gpu_gate(device& graphics)
        : context_(std::static_pointer_cast<detail::native_device>(
              detail::device_access::try_retain(graphics)))
    {
        if (context_ &&
            SUCCEEDED(context_->gpu->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate_))))
        {
            held_ = SUCCEEDED(context_->queue->Wait(gate_.Get(), 1));
        }
    }

    bool ready() const noexcept
    {
        return held_;
    } ///< A live queue wait protects this test.

    ~gpu_gate()
    {
        if (held_)
        {
            (void)gate_->Signal(1);
        }
    } ///< Never leave GPU teardown waiting behind a test failure.

    void open()
    {
        ASSERT_TRUE(held_);
        ASSERT_TRUE(SUCCEEDED(gate_->Signal(1)));
        held_ = false;
    } ///< Release work deterministically.
  private:
    std::shared_ptr<detail::native_device>
        context_;                       ///< Retained device until the gate is released.
    bool held_ = false;                 ///< Queue wait must be released on all exits.
    detail::com_ptr<ID3D12Fence> gate_; ///< Independent CPU-signaled completion gate.
};
} // namespace atlas::renderer::tests
