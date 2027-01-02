/**
 * @file
 * @brief Validate wire requests before admitting preview traffic.
 */

#include <atlas/ipc/preview_session.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace atlas::preview
{
namespace
{
/// @brief Reject missing budgets and observe cancellation at admission.
Admission check_limits(const call_limits& limits)
{
    if (limits.cancellation.stop_requested())
    {
        return CANCELLED;
    }

    if (limits.deadline == std::chrono::steady_clock::time_point::max())
    {
        return INVALID_REQUEST;
    }

    return std::chrono::steady_clock::now() >= limits.deadline ? DEADLINE_EXCEEDED : ACCEPTED;
}

/// @brief Rejected callers receive no information about another connection.
ControlReply reject(Admission status)
{
    ControlReply result;
    result.set_status(status);
    return result;
}

/// @brief Map structurally valid operations to the required negotiated feature.
Capability required_capability(const ControlRequest& request)
{
    switch (request.operation_case())
    {
        case ControlRequest::kEdit:
            return request.edit().document_xml().empty() ? CAPABILITY_UNSPECIFIED : EDITS;
        case ControlRequest::kCommand:
            return request.command().name().empty() ? CAPABILITY_UNSPECIFIED : COMMANDS;
        case ControlRequest::kInput:
            return !request.input().action().empty() && std::isfinite(request.input().x()) &&
                           std::isfinite(request.input().y())
                       ? INPUT
                       : CAPABILITY_UNSPECIFIED;
        case ControlRequest::kSelection:
            return SELECTION;
        default:
            return CAPABILITY_UNSPECIFIED;
    }
}
} // namespace

/// @brief Filter offers and allocate a generation only after validation.
ControlReply preview_session::open(const OpenRequest& request, const call_limits& limits)
{
    if (const auto status = check_limits(limits); status != ACCEPTED)
    {
        return reject(status);
    }

    if (!current_.session_id().empty())
    {
        return reject(ALREADY_CONNECTED);
    }

    if (request.info().protocol_version() != 2)
    {
        return reject(INCOMPATIBLE);
    }

    if (request.info().session_id().empty())
    {
        return reject(INVALID_REQUEST);
    }

    if (generation_ == std::numeric_limits<std::uint64_t>::max())
    {
        return reject(EXHAUSTED);
    }

    ControlReply reply;
    for (const auto feature : {EDITS, COMMANDS, INPUT, SELECTION, DIAGNOSTICS})
    {
        if (std::find(request.capabilities().begin(), request.capabilities().end(), feature) !=
            request.capabilities().end())
        {
            reply.add_capabilities(feature);
        }
    }

    if (const auto status = check_limits(limits); status != ACCEPTED)
    {
        return reject(status);
    }

    capabilities_ = reply.capabilities();
    current_.set_session_id(request.info().session_id());
    current_.set_generation(++generation_);
    reply.set_status(ACCEPTED);
    *reply.mutable_current() = current_;
    return reply;
}

/// @brief Check the complete base before any operation, including disconnect.
ControlReply preview_session::submit(const ControlRequest& request, const call_limits& limits)
{
    if (const auto status = check_limits(limits); status != ACCEPTED)
    {
        return reject(status);
    }

    if (current_.session_id().empty())
    {
        return reject(DISCONNECTED);
    }

    const auto& base = request.base();
    if (base.generation() != generation_ || base.session_id() != current_.session_id())
    {
        return reject(STALE_SESSION);
    }

    if (base.revision() != current_.revision())
    {
        return reject(STALE_REVISION);
    }

    ControlReply reply;
    reply.set_status(ACCEPTED);
    if (request.has_disconnect())
    {
        transport_lost(generation_);
        return reply;
    }

    const auto feature = required_capability(request);
    if (feature == CAPABILITY_UNSPECIFIED)
    {
        return reject(INVALID_REQUEST);
    }

    if (!supports(feature))
    {
        return reject(UNSUPPORTED);
    }

    if (feature == EDITS)
    {
        if (current_.revision() == std::numeric_limits<std::uint64_t>::max())
        {
            return reject(EXHAUSTED);
        }

        current_.set_revision(current_.revision() + 1);
    }

    *reply.mutable_current() = current_;
    return reply;
}

/// @brief The negotiated list contains each supported feature at most once.
bool preview_session::supports(Capability feature) const
{
    return std::find(capabilities_.begin(), capabilities_.end(), feature) != capabilities_.end();
}

/// @brief Drop findings from retired documents even when the session name is reused.
bool preview_session::attach_diagnostic(ControlReply& reply, const Diagnostic& finding) const
{
    const auto& base = reply.current();
    if (!supports(DIAGNOSTICS) || reply.status() != ACCEPTED ||
        base.session_id() != current_.session_id() || base.generation() != generation_ ||
        base.revision() != current_.revision())
    {
        return false;
    }

    *reply.add_diagnostics() = finding;
    return true;
}

/// @brief Retire the matching connection without resetting its generation counter.
void preview_session::transport_lost(std::uint64_t generation) noexcept
{
    if (generation == generation_)
    {
        current_.Clear();
        capabilities_.Clear();
    }
}
} // namespace atlas::preview
