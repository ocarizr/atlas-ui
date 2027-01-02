/**
 * @file
 * @brief Preview admission, connection fencing and wire compatibility.
 */

#include <atlas/ipc/preview_session.hpp>
#include <gtest/gtest.h>
#include <limits>

namespace
{
using namespace atlas::preview;
using namespace std::chrono_literals;

/// @brief Each case owns one disconnected endpoint and a bounded request.
class preview_session_tests : public ::testing::Test
{
  protected:
    /// @brief Endpoint under test.
    preview_session session;
    /// @brief Client feature offer.
    OpenRequest request;
    /// @brief Operation with an acknowledged base.
    ControlRequest control;
    /// @brief Default timeout for successful admissions.
    call_limits limits{std::chrono::steady_clock::now() + 5s, {}};

    /// @brief Prepare a client offering a future capability and two known ones.
    void SetUp() override
    {
        request.mutable_info()->set_session_id("editor");
        request.mutable_info()->set_protocol_version(2);
        request.add_capabilities(EDITS);
        request.add_capabilities(COMMANDS);
        request.add_capabilities(static_cast<Capability>(99));
        control.mutable_edit()->set_document_xml("<screen/>");
    }

    /// @brief Bind traffic to the accepted generation.
    void connect()
    {
        const auto reply = session.open(request, limits);
        ASSERT_EQ(reply.status(), ACCEPTED);
        *control.mutable_base() = reply.current();
    }
};

/// @brief A legacy greeting cannot silently authorize v2 control.
TEST_F(preview_session_tests, requires_version_two_and_identity)
{
    request.mutable_info()->set_protocol_version(1);
    EXPECT_EQ(session.open(request, limits).status(), INCOMPATIBLE);
    request.mutable_info()->set_protocol_version(2);
    request.mutable_info()->clear_session_id();
    EXPECT_EQ(session.open(request, limits).status(), INVALID_REQUEST);
    EXPECT_EQ(session.submit(control, limits).status(), DISCONNECTED);
}

/// @brief Ignore extensions and never replace an active owner.
TEST_F(preview_session_tests, negotiates_only_supported_capabilities)
{
    request.add_capabilities(EDITS);
    const auto reply = session.open(request, limits);
    ASSERT_EQ(reply.status(), ACCEPTED);
    ASSERT_EQ(reply.capabilities_size(), 2);
    EXPECT_EQ(reply.capabilities(0), EDITS);
    EXPECT_EQ(reply.capabilities(1), COMMANDS);
    EXPECT_EQ(session.open(request, limits).status(), ALREADY_CONNECTED);
}

/// @brief Only edits advance the document revision.
TEST_F(preview_session_tests, fences_stale_and_future_revisions)
{
    ASSERT_NO_FATAL_FAILURE(connect());
    const auto edited = session.submit(control, limits);
    ASSERT_EQ(edited.status(), ACCEPTED);
    EXPECT_EQ(edited.current().revision(), 1U);
    EXPECT_EQ(session.submit(control, limits).status(), STALE_REVISION);
    control.mutable_base()->set_revision(2);
    EXPECT_EQ(session.submit(control, limits).status(), STALE_REVISION);
    *control.mutable_base() = edited.current();
    control.mutable_command()->set_name("pause");
    EXPECT_EQ(session.submit(control, limits).current().revision(), 1U);
}

/// @brief Late traffic cannot disconnect a new generation with the same name.
TEST_F(preview_session_tests, reconnect_invalidates_old_traffic)
{
    ASSERT_NO_FATAL_FAILURE(connect());
    control.mutable_disconnect();
    EXPECT_EQ(session.submit(control, limits).status(), ACCEPTED);
    EXPECT_EQ(session.submit(control, limits).status(), DISCONNECTED);
    const auto next = session.open(request, limits);
    ASSERT_EQ(next.status(), ACCEPTED);
    EXPECT_EQ(session.submit(control, limits).status(), STALE_SESSION);
    *control.mutable_base() = next.current();
    control.mutable_base()->set_session_id("other");
    EXPECT_EQ(session.submit(control, limits).status(), STALE_SESSION);
    session.transport_lost(next.current().generation());
    ASSERT_NO_FATAL_FAILURE(connect());
    session.transport_lost(next.current().generation());
    EXPECT_EQ(session.submit(control, limits).status(), ACCEPTED);
}

/// @brief Cancellation and timeout cannot consume a revision or open a session.
TEST_F(preview_session_tests, checks_limits_before_mutation)
{
    std::stop_source stop;
    stop.request_stop();
    const call_limits cancelled{limits.deadline, stop.get_token()};
    const call_limits expired{std::chrono::steady_clock::now(), {}};
    EXPECT_EQ(session.open(request, cancelled).status(), CANCELLED);
    EXPECT_EQ(session.open(request, expired).status(), DEADLINE_EXCEEDED);
    EXPECT_EQ(session.open(request, {std::chrono::steady_clock::time_point::max(), {}}).status(),
              INVALID_REQUEST);
    ASSERT_NO_FATAL_FAILURE(connect());
    EXPECT_EQ(session.submit(control, cancelled).status(), CANCELLED);
    EXPECT_EQ(session.submit(control, expired).status(), DEADLINE_EXCEEDED);
    EXPECT_EQ(session.submit(control, limits).status(), ACCEPTED);
}

/// @brief Malformed and unnegotiated operations leave the current base usable.
TEST_F(preview_session_tests, validates_payload_and_capability)
{
    ASSERT_NO_FATAL_FAILURE(connect());
    control.clear_operation();
    EXPECT_EQ(session.submit(control, limits).status(), INVALID_REQUEST);
    control.mutable_edit();
    EXPECT_EQ(session.submit(control, limits).status(), INVALID_REQUEST);
    control.mutable_input()->set_action("activate");
    EXPECT_EQ(session.submit(control, limits).status(), UNSUPPORTED);
    control.mutable_selection()->set_element_id("button");
    EXPECT_EQ(session.submit(control, limits).status(), UNSUPPORTED);
    control.mutable_command()->set_name("resume");
    EXPECT_EQ(session.submit(control, limits).status(), ACCEPTED);
}

/// @brief Replay a frozen v2 offer including an unknown capability and field.
TEST_F(preview_session_tests, reads_version_two_offer_and_routes_interaction)
{
    constexpr char wire[] = "\x0a\x05\x08\x02\x12\x01s\x12\x03\x03\x04\x63\x78\x01";
    ASSERT_TRUE(request.ParseFromString(wire));
    ASSERT_NO_FATAL_FAILURE(connect());
    EXPECT_EQ(control.base().session_id(), "s");
    control.mutable_input()->set_action("press");
    control.mutable_input()->set_x(std::numeric_limits<float>::infinity());
    EXPECT_EQ(session.submit(control, limits).status(), INVALID_REQUEST);
    control.mutable_input()->set_x(42);
    EXPECT_EQ(session.submit(control, limits).status(), ACCEPTED);
    control.mutable_selection()->set_element_id("button");
    EXPECT_EQ(session.submit(control, limits).status(), ACCEPTED);
    control.mutable_selection()->clear_element_id();
    EXPECT_EQ(session.submit(control, limits).status(), ACCEPTED);
}

/// @brief Host diagnostics require negotiation and the current revision.
TEST_F(preview_session_tests, attaches_findings_only_to_current_negotiated_replies)
{
    Diagnostic finding;
    finding.set_code("missing_font");
    ASSERT_NO_FATAL_FAILURE(connect());
    auto first = session.submit(control, limits);
    EXPECT_FALSE(session.attach_diagnostic(first, finding));
    EXPECT_EQ(first.diagnostics_size(), 0);
    session.transport_lost(first.current().generation());
    request.add_capabilities(DIAGNOSTICS);
    ASSERT_NO_FATAL_FAILURE(connect());
    auto second = session.submit(control, limits);
    EXPECT_FALSE(session.attach_diagnostic(first, finding));
    ASSERT_TRUE(session.attach_diagnostic(second, finding));
    ASSERT_EQ(second.diagnostics_size(), 1);
    EXPECT_EQ(second.diagnostics(0).code(), "missing_font");
    *control.mutable_base() = second.current();
    ASSERT_EQ(session.submit(control, limits).status(), ACCEPTED);
    EXPECT_FALSE(session.attach_diagnostic(second, finding));
    EXPECT_EQ(second.diagnostics_size(), 1);
}
} // namespace
