/** @file @brief Editor graphics retain only the visible base packet across presentation. */
#include "editor_graphics.hpp"
#include <gtest/gtest.h>
#include <type_traits>

namespace atlas::editor::tests
{
static_assert(!std::is_constructible_v<decltype(editor_frames::snapshot::content),
                                       std::shared_ptr<const ui_renderer::frame_payload>>);

/// @brief Absent or inactive frames do not enter atlas upload or presentation.
TEST(editor_graphics_test, retains_only_visible_base_until_graphics_cleanup)
{
    jobs::job_system workers{2};
    window::window target{{"Editor handoff", 160, 120, false}};
    std::atomic<std::uint64_t> presented{0};
    std::weak_ptr<const editor_frame> retained;
    {
        editor_graphics handler{target.share_presentation(), workers, true, {}, presented};
        auto base = std::make_shared<editor_frame>();
        base->viewport = {0, 0, 160, 120};
        base->atlas = std::make_shared<const ui_text::glyph_atlas>(ui_text::glyph_atlas::pack({}));
        auto overlay = std::make_shared<editor_frame>();
        overlay->base = base;
        retained = base;
        base.reset();
        handler.render({1, {160, 120}});
        handler.render({2, {160, 120, 1, true}, overlay});
        handler.render({3, {160, 120, 1, false, true}, overlay});
        handler.render({4, {0, 120}, overlay});
        handler.render({5, {160, 0}, overlay});
        EXPECT_EQ(retained.use_count(), 1);
        EXPECT_EQ(presented.load(), 0U);
        const std::weak_ptr<const editor_frame> transient = overlay;
        handler.render({6, {160, 120}, std::move(overlay)});
        EXPECT_TRUE(transient.expired());
        EXPECT_FALSE(retained.expired());
        handler.drain();
        handler.shutdown();
    }
    EXPECT_TRUE(retained.expired());
}
} // namespace atlas::editor::tests
