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
// Field 1 = version 1, field 2 = 12 bytes. Keep these bytes independent of the writer.
constexpr char session_v1[] = "\x08\x01\x12\x0c"
                              "test-session"; ///< Session emitted with the original field numbers.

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

/// @brief Read an existing v1 envelope independently of the current generated writer.
TEST(protocol_tests, reads_version_one_session_bytes)
{
    atlas::preview::SessionInfo destination;
    ASSERT_TRUE(destination.ParseFromString(session_v1));
    EXPECT_EQ(destination.protocol_version(), 1U);
    EXPECT_EQ(destination.session_id(), "test-session");
}

/// @brief Reject a truncated session identity even when the version is complete.
TEST(protocol_tests, rejects_truncated_session_identity)
{
    std::string wire{session_v1};
    wire.pop_back();
    atlas::preview::SessionInfo destination;
    EXPECT_FALSE(destination.ParseFromString(wire));
}

/// @brief Verify creates the generated grpc client without sending requests.
TEST_F(grpc_protocol_tests, creates_the_generated_grpc_client_without_sending_requests)
{
    const auto channel = grpc::CreateChannel("localhost:1", grpc::InsecureChannelCredentials());
    const auto client = atlas::preview::PreviewControl::NewStub(channel);
    EXPECT_NE(client, nullptr);
}
