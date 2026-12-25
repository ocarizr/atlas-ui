/** @file @brief Renderer handoff packets retain immutable UI data without graphics ownership. */
#include <atlas/jobs/job_system.hpp>
#include <atlas/render_host/render_loop.hpp>
#include <atlas/ui/element_tree.hpp>
#include <atlas/ui_renderer/paint_renderer.hpp>
#include <gtest/gtest.h>

namespace
{
/// @brief Consume immutable paint through the same bounded channel used by application handlers.
class paint_consumer final : public atlas::ui_renderer::paint_frames::handler
{
  public:
    bool render(const atlas::ui_renderer::paint_frames::snapshot& frame) noexcept override
    {
        if (!frame.content)
        {
            return false;
        }

        const auto quads = frame.content->paint.quads();
        if (quads.size() != 1)
        {
            return false;
        }

        EXPECT_EQ(quads[0].bounds, (atlas::ui::layout_rect{0, 0, 100, 80}));
        return true;
    } ///< No authoring tree or job pool survives admission.
};
} // namespace

/// @brief Reject invalid public paint inputs without entering native recording.
TEST(UiFramePayload, RejectsMalformedGeometryAndMaterial)
{
    atlas::ui::material_style invalid;
    invalid.tint[0] = -1;
    EXPECT_FALSE(atlas::ui::valid_material(invalid));
    const auto clipped = atlas::ui::try_intersect_clip({0, 0, -1, 1}, {0, 0, 1, 1});
    EXPECT_FALSE(clipped);
    const auto empty = atlas::ui::try_intersect_clip({0, 0, 1, 1}, {2, 2, 1, 1});
    EXPECT_EQ(empty, (atlas::ui::layout_rect{2, 2, 0, 0}));
}

/// @brief Verify empty payload is an immutable render host packet.
TEST(UiFramePayload, EmptyPayloadIsAnImmutableRenderHostPacket)
{
    const auto payload =
        std::make_shared<const atlas::ui_renderer::frame_payload>(atlas::ui::paint_snapshot{});
    atlas::ui_renderer::paint_frames::snapshot frame;
    frame.content = payload;
    EXPECT_TRUE(payload->paint.quads().empty());
    EXPECT_EQ(frame.content.get(), payload.get());
}

/// @brief CPU packet lifetime is independent from authoring state, workers and handoff thread.
TEST(UiFramePayload, RetainsGeometryAfterAuthoringAndWorkerShutdown)
{
    atlas::ui_renderer::paint_frames::snapshot frame;
    frame.content = []
    {
        atlas::jobs::job_system workers{1};
        atlas::ui::element_tree tree;
        const auto root = tree.create();
        atlas::ui::paint_style style;
        style.fill = true;
        tree.set_paint(root, style);
        tree.set_viewport({0, 0, 100, 80});
        atlas::ui::layout_engine layout{workers.dispatcher()};
        atlas::ui::paint_engine paint{workers.dispatcher()};
        const auto source = tree.snapshot();
        return std::make_shared<const atlas::ui_renderer::frame_payload>(
            paint.calculate(source, layout.calculate(source)));
    }();
    atlas::ui_renderer::paint_frames::loop loop{[]() noexcept
                                                {
                                                    return std::make_unique<paint_consumer>();
                                                }};
    frame.id = 1;
    ASSERT_TRUE(loop.try_submit(std::move(frame)));
    EXPECT_TRUE(loop.try_stop_and_join(
                        []() noexcept
                        {
                        })
                    .has_value());
    EXPECT_EQ(loop.statistics().completed, 1U);
}
