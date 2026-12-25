/**
 * @file
 * @brief Simultaneously live declared-region validation and bounded findings.
 */

#include "access_registry.hpp"
#include "task_state.hpp"

#include <algorithm>
#include <bit>
#include <limits>
#include <optional>

namespace atlas::jobs::detail
{
namespace
{
/// @brief Reject invalid or overflowing declared-memory descriptors before registering them.
std::optional<access_region> checked_region(const memory_access& request)
{
    const auto begin = reinterpret_cast<std::uintptr_t>(request.data);
    if (!request.data || request.bytes > std::numeric_limits<std::uintptr_t>::max() - begin ||
        (request.mode != access_mode::read && request.mode != access_mode::write))
    {
        return std::nullopt;
    }

    return access_region{begin, begin + request.bytes, request.mode};
}

} // namespace

/// @brief Retain the scheduler configuration for live-access diagnostics.
access_registry::access_registry(job_sanitizer_options options) : options_{options}
{
}

/// @brief Retain a bounded access finding and account for report overflow.
void access_registry::record(diagnostic_kind kind, const std::string& name,
                             const std::string& other)
{
    if (diagnostics_.size() == options_.diagnostic_limit)
    {
        ++dropped_;
        return;
    }

    diagnostics_.push_back({kind,
                            kind == diagnostic_kind::possible_false_sharing
                                ? diagnostic_severity::warning
                                : diagnostic_severity::error,
                            name, other});
}

/// @brief Reject incompatible overlapping live declarations and record cache-line heuristic
/// warnings.
bool access_registry::check(const active_access& incoming)
{
    bool warned = false;
    for (const auto& existing : active_)
    {
        if (existing.owner == incoming.owner)
        {
            continue;
        }

        for (const auto& left : incoming.regions)
        {
            for (const auto& right : existing.regions)
            {
                if (left.mode == access_mode::read && right.mode == access_mode::read)
                {
                    continue;
                }

                if (left.begin < right.end && right.begin < left.end)
                {
                    record(diagnostic_kind::conflicting_access, incoming.name, existing.name);
                    return false;
                }

                const auto line = options_.cache_line_size;
                if (!warned && left.begin / line <= (right.end - 1) / line &&
                    right.begin / line <= (left.end - 1) / line)
                {
                    record(diagnostic_kind::possible_false_sharing, incoming.name, existing.name);
                    warned = true;
                }
            }
        }
    }

    return true;
}

/// @brief Validate and register simultaneous declared memory scopes, rejecting conflicting access.
access_registry::registration access_registry::acquire(const task_state& owner,
                                                       std::span<const memory_access> requests)
{
#if ATLAS_JOBS_SANITIZER
    std::vector<access_region> regions;
    regions.reserve(requests.size());
#else
    (void)owner;
#endif
    for (const auto& request : requests)
    {
        if (request.bytes == 0)
        {
            continue;
        }

        const auto region = checked_region(request);
        if (!region)
        {
            return registration::failure(job_failure{job_errc::invalid_access});
        }

#if ATLAS_JOBS_SANITIZER
        regions.push_back(*region);
#endif
    }

#if ATLAS_JOBS_SANITIZER
    if (!regions.empty())
    {
        active_access incoming{0, &owner, owner.name, std::move(regions)};
        const std::lock_guard lock{mutex_};
        if (next_token_ == std::numeric_limits<std::size_t>::max())
        {
            return registration::failure(job_failure{job_errc::identity_exhausted});
        }

        if (!check(incoming))
        {
            return registration::failure(job_failure{job_errc::conflicting_access});
        }

        incoming.token = next_token_++;
        active_.push_back(std::move(incoming));
        return registration::success(active_.back().token);
    }
#endif
    return registration::success(std::size_t{0});
}

/// @brief Retire owned registration state; scoped cleanup must not throw.
void access_registry::release(std::size_t token) noexcept
{
    const std::lock_guard lock{mutex_};
    std::erase_if(active_,
                  [token](const auto& item)
                  {
                      return item.token == token;
                  });
}

/// @brief Retire callback-scoped access registrations and report guards escaping their scope.
bool access_registry::finish(const task_state& owner)
{
#if ATLAS_JOBS_SANITIZER
    const std::lock_guard lock{mutex_};
    const auto removed = std::erase_if(active_,
                                       [&owner](const auto& item)
                                       {
                                           return item.owner == &owner;
                                       });
    if (removed != 0)
    {
        record(diagnostic_kind::escaped_access, owner.name);
        return true;
    }
#else
    (void)owner;
#endif
    return false;
}

/// @brief Copy bounded declared-access findings under the registry mutex; this does not invoke an
/// output or reset findings.
job_sanitizer_report access_registry::report() const
{
    const std::lock_guard lock{mutex_};
    return {static_cast<bool>(ATLAS_JOBS_SANITIZER), diagnostics_, dropped_};
}
} // namespace atlas::jobs::detail
