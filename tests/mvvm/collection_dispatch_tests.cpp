/** @file @brief Collection notifications share scalar owner ordering and lifecycle rules. */
#include <array>
#include <atlas/mvvm/view_model.hpp>
#include <functional>
#include <gtest/gtest.h>
#include <sstream>
#include <thread>

namespace atlas::mvvm::tests
{
namespace
{
/// @brief Retained callback adapter for lifecycle and dispatch assertions.
class collection_observer final : public observer
{
  public:
    std::function<void(const notification&, view_model&)> callback; ///< Owner callback body.

    /// @brief Retain one test callback without a model ownership cycle.
    explicit collection_observer(std::function<void(const notification&, view_model&)> value)
        : callback(std::move(value))
    {
    }

    /// @brief Forward the synchronous notification while its borrowed spans are valid.
    void on_notify(const notification& event, view_model& model) override
    {
        callback(event, model);
    }
};

/// @brief Shared scalar/collection fixture for mixed dispatch ordering.
definition source()
{
    definition data{"inventory", {{"ready", false}}};
    data.collections.push_back({"items", {{"count", std::int64_t{0}}}, {{1, {std::int64_t{1}}}}});
    return data;
}
} // namespace

/// @brief A callback sees the complete transaction between preceding and callback-produced scalars.
TEST(mvvm_collection_dispatch, AtomicPublicationAndMixedCommandsDeliverInOwnerOrder)
{
    const auto schema = compile(source());
    const auto slot = schema.collection("items");
    const auto count = schema.item_field(slot, "count");
    const auto ready = schema.field("ready");
    view_model model{schema};
    const auto item = model.capture(slot).item(0);
    std::vector<notification_kind> order;
    std::vector<collection_view> retained;
    std::shared_ptr<collection_observer> listener;
    listener = std::make_shared<collection_observer>(
        [&](const notification& event, view_model& owner)
        {
            order.push_back(event.kind);
            if (event.collection)
            {
                EXPECT_EQ(event.collection->changes.size(), 2);
                EXPECT_EQ(event.collection->changes[0].kind, collection_change_kind::field_changed);
                EXPECT_EQ(event.collection->changes[1].kind, collection_change_kind::inserted);
                EXPECT_EQ(owner.capture(slot).size(), 2);
                EXPECT_EQ(owner.capture(slot).integer(item, count), 9);
                EXPECT_EQ(event.collection->before.integer(item, count), 1);
                retained.push_back(event.collection->after);
                owner.set(ready, false);
                EXPECT_THROW(owner.flush(), std::logic_error);
                EXPECT_THROW(owner.reset(), std::logic_error);
                EXPECT_THROW(owner.subscribe(slot, listener), std::logic_error);
            }
        });
    model.subscribe(slot, listener);
    model.subscribe(ready, listener);
    model.begin_frame(1);
    model.set(ready, true);
    const std::vector edits{collection_edit::set(item, count, std::int64_t{9}),
                            collection_edit::insert(1, {2, {std::int64_t{2}}})};
    model.submit(slot, edits);
    model.flush();
    EXPECT_EQ(order, (std::vector{notification_kind::changed, notification_kind::collection,
                                  notification_kind::changed}));
    EXPECT_FALSE(model.boolean(ready));
    ASSERT_EQ(retained.size(), 1);
    EXPECT_EQ(retained[0].size(), 2);
}

/// @brief Retiring a later observer suppresses delivery and reused storage gets a fresh token.
TEST(mvvm_collection_dispatch, UnsubscriptionAndSlotReusePreserveRegistrationOrder)
{
    const auto schema = compile(source());
    const auto slot = schema.collection("items");
    const auto count = schema.item_field(slot, "count");
    view_model model{schema};
    const auto item = model.capture(slot).item(0);
    std::vector<int> order;
    subscription retired;
    auto first = std::make_shared<collection_observer>(
        [&](const notification&, view_model& owner)
        {
            order.push_back(1);
            owner.unsubscribe(retired);
        });
    model.subscribe(slot, first);
    auto second = std::make_shared<collection_observer>(
        [&](const notification&, view_model&)
        {
            order.push_back(2);
        });
    retired = model.subscribe(slot, second);
    const std::weak_ptr<observer> weak = second;
    second.reset();
    model.begin_frame(1);
    const std::vector edits{collection_edit::set(item, count, std::int64_t{2})};
    model.submit(slot, edits);
    model.flush();
    EXPECT_TRUE(weak.expired());
    EXPECT_EQ(order, (std::vector{1}));
    auto third = std::make_shared<collection_observer>(
        [&](const notification&, view_model&)
        {
            order.push_back(3);
        });
    const auto replacement = model.subscribe(slot, third);
    EXPECT_NE(replacement.sequence, retired.sequence);
    model.unsubscribe(retired);
    const std::vector again{collection_edit::set(item, count, std::int64_t{3})};
    model.submit(slot, again);
    model.flush();
    EXPECT_EQ(order, (std::vector{1, 1, 3}));
}

/// @brief A faulty callback leaves atomic committed state visible and requires explicit recovery.
TEST(mvvm_collection_dispatch, FailureRetainsCommittedTransactionAndDiscardsLaterWork)
{
    const auto schema = compile(source());
    const auto slot = schema.collection("items");
    const auto count = schema.item_field(slot, "count");
    view_model model{schema};
    const auto item = model.capture(slot).item(0);
    int healthy = 0;
    auto bad = std::make_shared<collection_observer>(
        [](const notification&, view_model&)
        {
            throw std::runtime_error("observer failed");
        });
    const auto token = model.subscribe(slot, bad);
    model.subscribe(slot, std::make_shared<collection_observer>(
                              [&](const notification&, view_model&)
                              {
                                  ++healthy;
                              }));
    model.begin_frame(1);
    const std::vector edits{collection_edit::replace(item, {std::int64_t{9}})};
    model.submit(slot, edits);
    const std::vector later{collection_edit::remove(item)};
    model.submit(slot, later);
    EXPECT_THROW(model.flush(), std::runtime_error);
    EXPECT_TRUE(model.inspect().failed);
    EXPECT_EQ(healthy, 1);
    EXPECT_EQ(model.capture(slot).integer(item, count), 9);
    EXPECT_THROW(model.submit(slot, later), std::logic_error);
    model.unsubscribe(token);
    model.reset();
    model.begin_frame(2);
    model.submit(slot, later);
    model.flush();
    EXPECT_EQ(model.capture(slot).size(), 0);
}

/// @brief Equal edits are silent and reset discards pending changes without restoring budgets.
TEST(mvvm_collection_dispatch, CancellationAndEqualWritesDoNotNotify)
{
    const auto schema = compile(source());
    const auto slot = schema.collection("items");
    const auto count = schema.item_field(slot, "count");
    view_model model{schema};
    int callbacks = 0;
    model.subscribe(slot, std::make_shared<collection_observer>(
                              [&](const notification&, view_model&)
                              {
                                  ++callbacks;
                              }));
    const auto item = model.capture(slot).item(0);
    model.begin_frame(1);
    const std::vector equal{collection_edit::set(item, count, std::int64_t{1}),
                            collection_edit::replace(item, {std::int64_t{1}}),
                            collection_edit::move(item, 0)};
    model.submit(slot, equal);
    model.flush();
    EXPECT_EQ(callbacks, 0);
    const std::vector remove{collection_edit::remove(item)};
    model.submit(slot, remove);
    model.reset();
    model.flush();
    EXPECT_EQ(callbacks, 0);
    EXPECT_EQ(model.capture(slot).size(), 1);
    EXPECT_EQ(model.inspect().commands, 4);
}

/// @brief Workers read immutable captures while mutable model access remains owner-only.
TEST(mvvm_collection_dispatch, CapturesOutliveOwnerAndPermitWorkerReads)
{
    const auto schema = compile(source());
    const auto slot = schema.collection("items");
    const auto count = schema.item_field(slot, "count");
    auto model = std::make_unique<view_model>(schema);
    const auto snapshot = model->capture(slot);
    {
        std::jthread worker{[&]
                            {
                                EXPECT_THROW(model->capture(slot), std::logic_error);
                                EXPECT_EQ(snapshot.integer(snapshot.item(0), count), 1);
                            }};
    }
    model.reset();
    EXPECT_EQ(snapshot.integer(snapshot.item(0), count), 1);
}

/// @brief Collection feedback consumes the shared callback budget and reports dispatch failure.
TEST(mvvm_collection_dispatch, CallbackFeedbackIsIterativeBoundedAndDiagnosed)
{
    const auto schema = compile(source());
    const auto slot = schema.collection("items");
    const auto count = schema.item_field(slot, "count");
    diagnostics::logging_options options;
    options.asynchronous = false;
    auto log = std::make_shared<diagnostics::logger>(options);
    auto profile = std::make_shared<diagnostics::profiler>();
    const diagnostics::services services{log, profile};
    view_model model{schema, {.max_callbacks = 2}, {}, services};
    const auto item = model.capture(slot).item(0);
    model.subscribe(slot,
                    std::make_shared<collection_observer>(
                        [&](const notification&, view_model& owner)
                        {
                            const auto value = owner.capture(slot).integer(item, count);
                            const std::array next{collection_edit::set(item, count, value + 1)};
                            owner.submit(slot, next);
                        }));
    model.begin_frame(1);
    const std::array edits{collection_edit::set(item, count, std::int64_t{2})};
    model.submit(slot, edits);
    EXPECT_THROW(model.flush(), std::overflow_error);
    EXPECT_TRUE(model.inspect().failed);
    EXPECT_EQ(model.inspect().callbacks, 2);
    EXPECT_EQ(model.capture(slot).integer(item, count), 4);
    EXPECT_GE(log->statistics().written, 1);
    std::ostringstream trace;
    EXPECT_TRUE(profile->write_chrome_trace(trace));
    for (const auto name : {"mvvm.collection.admit", "mvvm.callback", "mvvm.flush"})
    {
        EXPECT_EQ(trace.str().find(name) != std::string::npos,
                  diagnostics::instrumentation_enabled);
    }

    EXPECT_EQ(profile->statistics().errors, 0);
}
} // namespace atlas::mvvm::tests
