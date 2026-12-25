/** @file @brief Locale fallback, immutable resolution and cleanup-safe publication. */
#include "support.hpp"
#include <sstream>
#include <thread>

namespace atlas::localization::tests
{
/// @brief Explicit publication buffers must stay idle across normalized no-op selections.
TEST_F(context_fixture, observes_publication_allocation_requests)
{
    const auto initial = accepted(source->publication_stats());
    ASSERT_TRUE(source->select("EN").has_value());
    EXPECT_EQ(accepted(source->publication_stats()).calls, initial.calls);
    auto token = accepted(source->observe(
        [](auto) noexcept
        {
            return true;
        }));
    ASSERT_TRUE(source->select("ar").has_value());
    const auto published = accepted(source->publication_stats());
    EXPECT_EQ(published.calls - initial.calls, 2U);
    EXPECT_GT(published.requested_bytes, initial.requested_bytes);
}

/// @brief Requested and translation locales stay distinct during exact/parent/default fallback.
TEST_F(context_fixture, resolves_exact_parent_and_default_with_stable_handles)
{
    auto title = accepted(source->key("title"));
    auto fallback = accepted(source->key("only_default"));
    EXPECT_EQ(accepted(source->resolve(title)).text, "Settings");
    ASSERT_TRUE(source->select("PT-br").has_value());
    EXPECT_EQ(accepted(source->selected_language()), "pt-br");
    EXPECT_EQ(accepted(source->resolve(title)).text, "Configurações");
    EXPECT_EQ(accepted(source->resolve(title)).locale, "pt");
    EXPECT_EQ(accepted(source->resolve(fallback)).locale, "en");
    EXPECT_EQ(accepted(source->resolve(accepted(source->key("empty")))).text, " ");
    ASSERT_TRUE(source->select("de-DE").has_value());
    EXPECT_EQ(accepted(source->resolve(title)).text, "Settings");
    rejected(source->key("missing"), catalog_errc::unknown_key);
}

/// @brief Fallback plurals must use the translated language, never the requested one.
TEST_F(context_fixture, plurals_use_translation_locale_and_require_count)
{
    std::string actual;
    auto translated = accepted(context::create(fixture(),
                                               [&](std::string_view tag, double count) noexcept
                                               {
                                                   actual = tag;
                                                   return fake_rule(tag, count);
                                               }));
    ASSERT_NE(translated, nullptr);
    ASSERT_TRUE(translated->select("pt-br").has_value());
    const auto key = accepted(translated->key("items"));
    EXPECT_EQ(accepted(translated->resolve(key, 1)).text, "One item");
    EXPECT_EQ(actual, "en");
    EXPECT_EQ(accepted(translated->resolve(key, 2)).text, "Items");
    rejected(translated->resolve(key), catalog_errc::missing_count);
}

/// @brief Subscriptions run in registration order and observe the fully committed new revision.
TEST_F(context_fixture, notifies_once_on_change_and_disallows_recursive_mutation)
{
    std::vector<int> order;
    auto first = accepted(source->observe(
        [&](auto revision) noexcept
        {
            order.push_back(1);
            EXPECT_EQ(accepted(source->revision()), revision);
            rejected(source->select("en"), catalog_errc::notifying);
            return true;
        }));
    auto second = accepted(source->observe(
        [&](auto) noexcept
        {
            order.push_back(2);
            return false;
        }));
    auto third = accepted(source->observe(
        [&](auto) noexcept
        {
            order.push_back(3);
            return true;
        }));
    ASSERT_TRUE(source->select("en").has_value());
    EXPECT_TRUE(order.empty());
    EXPECT_EQ(accepted(source->revision()), 1U);
    ASSERT_TRUE(source->select("ar").has_value());
    EXPECT_EQ(order, (std::vector<int>{1, 2, 3}));
    EXPECT_EQ(accepted(source->resolve(accepted(source->key("title")))).direction,
              text_direction::right_to_left);
}

/// @brief Cancellation within a captured batch suppresses later callbacks without stale references.
TEST_F(context_fixture, token_reset_and_move_cancel_the_correct_registration)
{
    unsigned calls = 0;
    subscription later;
    auto first = accepted(source->observe(
        [&](auto) noexcept
        {
            later.reset();
            return true;
        }));
    later = accepted(source->observe(
        [&](auto) noexcept
        {
            ++calls;
            return true;
        }));
    ASSERT_TRUE(source->select("pt").has_value());
    EXPECT_EQ(calls, 0U);
    auto another = accepted(source->observe(
        [&](auto) noexcept
        {
            ++calls;
            return true;
        }));
    subscription moved = std::move(another);
    ASSERT_TRUE(source->select("ar").has_value());
    EXPECT_EQ(calls, 1U);
    moved.reset();
    ASSERT_TRUE(source->select("en").has_value());
    EXPECT_EQ(calls, 1U);
}

/// @brief Exercise schema drift and typed rejection through the same publication boundary.
class rejected_reload : public context_fixture, public ::testing::WithParamInterface<bool>
{
};

/// @brief A rejected schema/definition or cancelled reload leaves revisions and prior outputs
/// intact.
TEST_P(rejected_reload, reload_is_atomic_and_stable_across_source_reordering)
{
    auto key = accepted(source->key("title"));
    auto retained = accepted(source->resolve(key));
    unsigned notifications = 0;
    auto observer = accepted(source->observe(
        [&](auto) noexcept
        {
            ++notifications;
            return true;
        }));
    auto invalid = fixture();
    if (GetParam())
    {
        invalid.languages[1].messages.front().key = "unknown";
    }
    else
    {
        invalid.languages[0].messages.pop_back();
    }

    rejected(source->reload(std::move(invalid)),
             GetParam() ? catalog_errc::unknown_key : catalog_errc::schema_changed);
    EXPECT_EQ(accepted(source->revision()), 1U);
    EXPECT_EQ(notifications, 0U);
    EXPECT_EQ(accepted(source->resolve(key)).text, "Settings");
    std::stop_source stop;
    stop.request_stop();
    rejected(source->reload(fixture(), stop.get_token()), catalog_errc::cancelled);
    auto changed = fixture();
    std::reverse(changed.languages.begin(), changed.languages.end());
    changed.languages.back().messages[0].text = "New settings";
    ASSERT_TRUE(source->reload(std::move(changed)).has_value());
    EXPECT_EQ(notifications, 1U);
    EXPECT_EQ(accepted(source->resolve(key)).text, "New settings");
    EXPECT_EQ(retained.text, "Settings");
}

INSTANTIATE_TEST_SUITE_P(publication, rejected_reload, ::testing::Bool());

/// @brief Keys cannot cross contexts and native owner state cannot be read from a worker.
TEST_F(context_fixture, rejects_foreign_keys_and_worker_access)
{
    auto other = accepted(context::create(fixture(), fake_rule));
    ASSERT_NE(other, nullptr);
    rejected(other->resolve(accepted(source->key("title"))), catalog_errc::invalid_handle);
    bool denied = false;
    std::thread worker{[&]
                       {
                           const auto read = source->revision();
                           denied = read.error_if() &&
                                    read.error_if()->code == catalog_errc::wrong_owner;
                       }};
    worker.join();
    EXPECT_TRUE(denied);
}

/// @brief Retained text and cancellation tokens do not borrow a destroyed context.
TEST(localized_lifetime, retains_owned_text_and_supports_owner_destruction_during_callback)
{
    auto source = accepted(context::create(fixture(), fake_rule));
    ASSERT_NE(source, nullptr);
    auto text = accepted(source->resolve(accepted(source->key("title"))));
    auto token = accepted(source->observe(
        [&](auto) noexcept
        {
            source.reset();
            return true;
        }));
    ASSERT_TRUE(source->select("ar").has_value());
    EXPECT_FALSE(source);
    EXPECT_EQ(text.text, "Settings");
    token.reset();
}

/// @brief Registration storage remains bounded and cancelled slots can be reused.
TEST_F(context_fixture, bounds_observers_and_reclaims_cancelled_registrations)
{
    std::vector<subscription> tokens;
    tokens.reserve(1024);
    for (unsigned i = 0; i < 1024; ++i)
    {
        auto registered = source->observe(
            [](auto) noexcept
            {
                return true;
            });
        ASSERT_NE(registered.value_if(), nullptr);
        tokens.push_back(std::move(*registered.value_if()));
    }

    rejected(source->observe(
                 [](auto) noexcept
                 {
                     return true;
                 }),
             catalog_errc::observer_limit);
    tokens.clear();
    EXPECT_TRUE(source
                    ->observe(
                        [](auto) noexcept
                        {
                            return true;
                        })
                    .has_value());
}

/// @brief Cancelling an idle registration releases captured resources without a locale change.
TEST_F(context_fixture, cancellation_releases_capture_immediately)
{
    auto payload = std::make_shared<int>(1);
    std::weak_ptr<int> retained = payload;
    auto token = accepted(source->observe(
        [hold = payload](auto) noexcept
        {
            (void)hold;
            return true;
        }));
    payload.reset();
    ASSERT_FALSE(retained.expired());
    token.reset();
    EXPECT_TRUE(retained.expired());
}

/// @brief Explicit profiling captures parsing/publication/resolution and respects compile policy.
TEST(localization_diagnostics, records_injected_operations_and_parse_failures)
{
    diagnostics::services sinks{{}, std::make_shared<diagnostics::profiler>()};
    auto data = accepted(parse_xml(
        R"(<localization fallback="en"><language tag="en" direction="ltr"><string key="title">Settings</string></language></localization>)",
        sinks));
    auto source = accepted(context::create(std::move(data), fake_rule, sinks));
    ASSERT_NE(source, nullptr);
    ASSERT_TRUE(source->select("en-us").has_value());
    EXPECT_TRUE(source->resolve(accepted(source->key("title"))).has_value());
    rejected(parse_xml("<wrong/>", sinks), catalog_errc::xml_structure);
    std::ostringstream trace;
    EXPECT_TRUE(sinks.profile->write_chrome_trace(trace));
    for (const char* name : {"localization.parse", "localization.construct", "localization.publish",
                             "localization.resolve"})
    {
        EXPECT_EQ(trace.str().find(name) != std::string::npos,
                  diagnostics::instrumentation_enabled);
    }
}
} // namespace atlas::localization::tests
