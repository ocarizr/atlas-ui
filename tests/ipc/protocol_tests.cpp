/**
 * @file
 * @brief Behavioral coverage for protocol with isolated scenario ownership and cleanup.
 */

#include <atlas/ipc/grpc_client.hpp>
#include <gtest/gtest.h>

#include <chrono>
#include <grpc/grpc.h>
#include <session.grpc.pb.h>
#include <string>
#include <thread>

namespace
{
/// @brief Keep the runtime alive through client destruction and join its asynchronous cleanup.
class grpc_protocol_tests : public ::testing::Test
{
  protected:
    /// @brief Own one runtime reference before any channel or credentials are constructed.
    void SetUp() override
    {
        grpc_init();
    }

    /// @brief Drain the runtime after test-local clients are gone, before process teardown.
    void TearDown() override
    {
        grpc_shutdown();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{5};
        while (grpc_is_initialized() != 0 && std::chrono::steady_clock::now() < deadline)
        {
            std::this_thread::yield();
        }

        EXPECT_EQ(grpc_is_initialized(), 0)
            << "gRPC runtime cleanup did not finish before process exit";
    }
};
} // namespace

/// @brief Verify round trips the versioned session envelope.
TEST(protocol_tests, round_trips_the_versioned_session_envelope)
{
    atlas::preview::SessionInfo source;
    source.set_protocol_version(1);
    source.set_session_id("test-session");
    atlas::preview::SessionInfo destination;
    ASSERT_TRUE(destination.ParseFromString(source.SerializeAsString()));
    EXPECT_EQ(destination.protocol_version(), 1U);
    EXPECT_EQ(destination.session_id(), "test-session");
}

/// @brief Verify rejects malformed wire data.
TEST(protocol_tests, rejects_malformed_wire_data)
{
    atlas::preview::SessionInfo destination;
    EXPECT_FALSE(destination.ParseFromString(std::string(1, static_cast<char>(0xFF))));
}

/// @brief Verify creates the generated grpc client without sending requests.
TEST_F(grpc_protocol_tests, creates_the_generated_grpc_client_without_sending_requests)
{
    const auto channel = grpc::CreateChannel("localhost:1", grpc::InsecureChannelCredentials());
    const auto client = atlas::preview::PreviewControl::NewStub(channel);
    EXPECT_NE(client, nullptr);
}
