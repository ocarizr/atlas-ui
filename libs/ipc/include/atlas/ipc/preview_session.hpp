/**
 * @file
 * @brief Admission state for one serialized preview endpoint.
 */

#pragma once

#include <chrono>
#include <cstdint>
#include <session.pb.h>
#include <stop_token>

namespace atlas::preview
{
/// @brief The transport converts its remaining budget to a local monotonic deadline.
struct call_limits
{
    /// @brief Absolute local expiry, never infinite.
    std::chrono::steady_clock::time_point deadline;
    /// @brief Cancellation observed before admission.
    std::stop_token cancellation;
};

/// @brief One owner serializes admission and dispatch, including transport loss.
class preview_session final
{
  public:
    /// @brief Start with no active connection.
    preview_session() = default;
    /// @brief A connection has a single owner.
    preview_session(const preview_session&) = delete;
    /// @brief Prevent duplication of generation state.
    preview_session& operator=(const preview_session&) = delete;

    /// @brief Negotiate a new connection starting at revision zero.
    [[nodiscard]] ControlReply open(const OpenRequest& request, const call_limits& limits);

    /// @brief Admit one operation. An accepted edit reserves its new revision.
    [[nodiscard]] ControlReply submit(const ControlRequest& request, const call_limits& limits);

    /// @brief Append a finding only while the acknowledged document is current.
    [[nodiscard]] bool attach_diagnostic(ControlReply& reply, const Diagnostic& finding) const;

    /// @brief Ignore delayed notifications from a retired connection.
    void transport_lost(std::uint64_t generation) noexcept;

  private:
    /// @brief Check membership in the negotiated subset.
    [[nodiscard]] bool supports(Capability feature) const;

    /// @brief Empty identity denotes a disconnected endpoint.
    SessionRevision current_;
    /// @brief Retained across disconnects to fence late requests.
    std::uint64_t generation_{};
    /// @brief Unique features acknowledged on open.
    google::protobuf::RepeatedField<int> capabilities_;
};
} // namespace atlas::preview
