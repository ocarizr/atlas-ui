/** @file @brief Injected allocation failures preserve publications and release candidate resources.
 */
#include "../ui/resource_test_support.hpp"
#include <atlas/ui_content/item_generation.hpp>
#include <gtest/gtest.h>

namespace atlas::ui_content::tests
{
/// @brief Cover ordinary entries and the additional virtual geometry/input transaction.
class generation_resource_test : public testing::TestWithParam<bool>
{
};

/// @brief Every observed PMR failure in generation staging leaves the old hierarchy usable.
TEST_P(generation_resource_test, EveryStagingAllocationCanFailWithoutLeaking)
{
    const auto schema =
        mvvm::compile({"items", {}, {}, {}, {{"records", {{"height", 10.0}}, {{1, {10.0}}}}}});
    auto model = std::make_shared<mvvm::view_model>(schema);
    const auto collection = schema.collection("records");
    bool reached_success = false;
    for (std::size_t allowed = 0; allowed < 256 && !reached_success; ++allowed)
    {
        auto memory = std::make_shared<ui::tests::failing_resource>();
        {
            ui::element_tree tree{{.max_elements = 16}, memory};
            const auto root = tree.create();
            tree.set_panel(root, GetParam() ? ui::panel_layout{ui::scroll_layout{}}
                                            : ui::panel_layout{ui::vertical_layout{}});
            generation_policy policy;
            if (GetParam())
            {
                policy.virtualization =
                    generation_virtualization{.height_field = "height", .overscan = 0};
            }

            ui::input_session input{tree, {.max_nodes = 16, .max_bindings = 16}, memory};
            generation_session session{tree, input, {}, memory};
            const auto host = session.add(root, model, collection,
                                          {.create =
                                               [](entry_context& context)
                                           {
                                               context.bind(context.root(), {}, {true, true, true});
                                               context.input().configure_accessibility(
                                                   context.root(), {.name = "Entry"});
                                           }},
                                          policy);
            if (GetParam())
            {
                session.set_viewport(host, {.height = 10});
            }

            const auto baseline = memory->live_bytes;
            memory->remaining = allowed;
            try
            {
                session.synchronize();
                reached_success = true;
            }
            catch (const std::bad_alloc&)
            {
                EXPECT_EQ(tree.size(), 1);
                EXPECT_TRUE(session.entries(host).empty());
                EXPECT_EQ(memory->live_bytes, baseline);
            }

            memory->remaining = std::numeric_limits<std::size_t>::max();
            session.synchronize();
            EXPECT_EQ(tree.size(), GetParam() ? 4 : 2);
        }
        EXPECT_EQ(memory->live_bytes, 0);
    }

    EXPECT_TRUE(reached_success);
}

INSTANTIATE_TEST_SUITE_P(Policies, generation_resource_test, testing::Bool(),
                         [](const testing::TestParamInfo<bool>& info)
                         {
                             return info.param ? "Virtual" : "Ordinary";
                         });
} // namespace atlas::ui_content::tests
