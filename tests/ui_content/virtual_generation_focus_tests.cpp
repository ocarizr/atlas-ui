/** @file @brief Logical focus survives recycling and empty-source retirement. */
#include <atlas/input/key.hpp>
#include <atlas/jobs/job_system.hpp>
#include <atlas/ui/layout_engine.hpp>
#include <atlas/ui_content/item_generation.hpp>
#include <gtest/gtest.h>

namespace atlas::ui_content::tests
{
/// @brief A focusable external control has no generated-entry bookkeeping.
class external_focus_handler final : public ui::input_handler
{
    ui::event_response on_event(const ui::routed_event&, ui::command_buffer&) override
    {
        return {};
    } ///< Allow ordinary focus routing.
};

/// @brief Each fact owns a fresh source, layout workers and complete input frame boundaries.
class virtual_generation_focus : public testing::Test
{
  protected:
    void SetUp() override
    {
        viewport = tree.create();
        tree.set_panel(viewport, ui::scroll_layout{});
        tree.set_viewport({0, 0, 100, 30});
        generation_policy policy;
        policy.virtualization = generation_virtualization{.height = 10, .overscan = 1};
        host = session.add(viewport, model, collection,
                           {.create =
                                [](entry_context& context)
                            {
                                context.bind(context.root(), {}, {true, true, false});
                                const auto child = context.tree().create(context.root());
                                context.name("button", child);
                                context.bind(child, {}, {true, true, true});
                            }},
                           policy);
        session.set_viewport(host, {.height = 30});
        session.synchronize();
    } ///< Register one virtual host whose ordinary widget root has no focus binding.

    void open()
    {
        const auto snapshot = tree.snapshot();
        input.begin_frame(++frame, snapshot, layout.calculate(snapshot));
        session.restore_focus();
    } ///< Capture the committed tree before restoring logical focus.

    void finish()
    {
        input.tick();
        input.late_tick();
        input.end_frame();
        tree.apply(tree.commands().seal());
    } ///< Drain lifecycle work before editing the source or realizing another window.

    jobs::job_system workers{2};                    ///< Joined before source state is released.
    ui::layout_engine layout{workers.dispatcher()}; ///< Shared exact geometry.
    std::shared_ptr<mvvm::view_model> model = std::make_shared<mvvm::view_model>(mvvm::compile(
        {"items",
         {},
         {},
         {},
         {{"records",
           {{"value", false}},
           {{1, {true}}, {2, {false}}, {3, {false}}, {4, {false}}, {5, {false}}}}}})); ///< Typed
                                                                                       ///< records.
    mvvm::collection_handle collection = model->description().collection("records");   ///< Source.
    ui::element_tree tree;                   ///< Mutable only between input frames.
    ui::input_session input{tree};           ///< Own bounded retained callbacks.
    generation_session session{tree, input}; ///< Retires before borrowed input and tree.
    ui::element_handle viewport{};           ///< Logical focus proxy.
    std::size_t host = 0;                    ///< Session host ID.
    std::uint64_t frame = 0;                 ///< Increasing input frame identity.
};

/// @brief Noninteractive widget roots use the viewport while preserving the requested identity.
TEST_F(virtual_generation_focus, RevealAndKeyboardUseLogicalItems)
{
    const auto source = model->capture(collection);
    session.request_focus(host, source.item(4));
    session.synchronize();
    EXPECT_EQ(session.focused(host), source.item(4));
    EXPECT_FLOAT_EQ(session.statistics(host).offset, 20);
    open();
    EXPECT_EQ(input.focused(), viewport);
    const std::array events{
        ui::input_event{ui::input_kind::key_down, {}, static_cast<unsigned>(input::key::home)}};
    input.process(events);
    finish();
    session.synchronize();
    EXPECT_EQ(session.focused(host), source.item(0));
    EXPECT_FLOAT_EQ(session.statistics(host).offset, 0);
}

/// @brief A performed action on the proxy starts at the first item and accumulates queued keys.
TEST_F(virtual_generation_focus, ProxyNavigationStartsWithoutALogicalSelection)
{
    const auto source = model->capture(collection);
    session.configure_navigation(host, {.next = 12});
    open();
    input.focus(viewport);
    const std::array events{
        ui::input_event{.kind = ui::input_kind::action,
                        .action = input::action_event{.action = 12,
                                                      .phase = input::action_phase::performed,
                                                      .frame = frame}},
        ui::input_event{ui::input_kind::key_down, {}, static_cast<unsigned>(input::key::down)}};
    input.process(events);
    EXPECT_FALSE(session.focused(host));
    EXPECT_EQ(input.focused(), viewport);
    finish();
    session.synchronize();
    EXPECT_EQ(session.focused(host), source.item(1));
}

/// @brief Recycle an entire entry and restore its named descendant after an ignored action.
TEST_F(virtual_generation_focus, CancelledNavigationPreservesDescendantAcrossRecycling)
{
    const auto source = model->capture(collection);
    session.configure_navigation(host, {.last = 14});
    const auto original = session.entries(host).front();
    open();
    input.focus(session.find(original, "button"));
    input.process({});
    finish();

    auto scroll = std::get<ui::scroll_layout>(tree.panel(viewport));
    scroll.offset.y = 20;
    tree.set_panel(viewport, scroll);
    session.synchronize();
    EXPECT_FALSE(session.accepts(original));
    open();
    EXPECT_EQ(input.focused(), viewport);
    input.process(std::array{ui::input_event{
        .kind = ui::input_kind::action,
        .action = input::action_event{
            .action = 14, .phase = input::action_phase::cancelled, .frame = frame}}});
    finish();

    scroll.offset.y = 0;
    tree.set_panel(viewport, scroll);
    session.synchronize();
    EXPECT_EQ(session.focused(host), source.item(0));
    open();
    EXPECT_EQ(input.focused(), session.find(session.entries(host).front(), "button"));
    input.process({});
    finish();
}

/// @brief Removing every present record retires the identity and restores one safe focus proxy.
TEST_F(virtual_generation_focus, EmptySourceClearsIdentityWithoutLosingProxy)
{
    const auto source = model->capture(collection);
    session.request_focus(host, source.item(0));
    session.synchronize();
    open();
    input.process({});
    finish();
    model->begin_frame(1);
    std::vector<mvvm::collection_edit> edits;
    edits.reserve(source.size());
    for (std::size_t i = 0; i < source.size(); ++i)
    {
        edits.push_back(mvvm::collection_edit::remove(source.item(i)));
    }

    model->submit(collection, edits);
    model->flush();
    session.synchronize();
    open();
    EXPECT_FALSE(session.focused(host));
    EXPECT_EQ(input.focused(), viewport);
    input.process({});
    finish();
}

/// @brief Manual movement proxies offscreen focus and releasing focus prevents later stealing.
TEST_F(virtual_generation_focus, ScrollProxiesLogicalFocusAndExternalFocusReleasesIt)
{
    const auto source = model->capture(collection);
    session.request_focus(host, source.item(0));
    session.synchronize();
    open();
    input.process({});
    finish();
    auto scroll = std::get<ui::scroll_layout>(tree.panel(viewport));
    scroll.offset.y = 20;
    tree.set_panel(viewport, scroll);
    session.synchronize();
    open();
    EXPECT_EQ(input.focused(), viewport);
    EXPECT_EQ(session.focused(host), source.item(0));
    input.process({});
    finish();
    const auto outside = tree.create();
    input.bind(outside, std::make_shared<external_focus_handler>(), {true, true, true});
    open();
    input.focus(outside);
    input.process({});
    finish();
    session.synchronize();
    open();
    EXPECT_EQ(input.focused(), outside);
    EXPECT_FALSE(session.focused(host));
    input.process({});
    finish();
}

/// @brief A leading source insertion preserves the identity anchor through input preparation.
TEST_F(virtual_generation_focus, SourceInsertionCompensatesTheLogicalAnchorOnce)
{
    auto scroll = std::get<ui::scroll_layout>(tree.panel(viewport));
    scroll.offset.y = 10;
    tree.set_panel(viewport, scroll);
    session.synchronize();
    const auto source = model->capture(collection);
    session.request_focus(host, source.item(1));
    session.synchronize();
    open();
    input.process({});
    finish();
    model->begin_frame(1);
    const std::array edits{mvvm::collection_edit::insert(0, {9, {true}})};
    model->submit(collection, edits);
    model->flush();
    session.synchronize();
    EXPECT_EQ(session.statistics(host).offset, 20);
    open();
    EXPECT_EQ(std::get<ui::scroll_layout>(tree.panel(viewport)).offset.y, 20);
    input.process({});
    finish();
}
} // namespace atlas::ui_content::tests
