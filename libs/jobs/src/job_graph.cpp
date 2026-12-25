/**
 * @file
 * @brief Coordinator-built DAG snapshots, stable named failures and node ownership.
 */

#include <atlas/jobs/job_graph.hpp>

#include "graph_state.hpp"

#include <algorithm>
#include <iterator>
#include <limits>
#include <utility>

namespace atlas::jobs
{
/// @brief Private implementation state; callers interact through the enclosing public API.
struct job_graph::impl
{
    /// @brief Coordinator-built graph node with callback ownership and dependency edges.
    struct node
    {
        /// @brief Owned or call-scoped diagnostic name, according to the enclosing observation
        /// contract.
        std::string name;
        /// @brief User-owned graph/legacy callback, invoked only after prerequisites become
        /// eligible.
        job_callback callback;
        /// @brief Dependent node indices released by prerequisite completion.
        std::vector<std::size_t> successors;
    };

    /// @brief Stable owner token used for builder/runtime identity checks.
    std::shared_ptr<const void> identity{std::make_shared<const int>(0)};
    /// @brief Owned graph nodes with immutable accepted topology and synchronized results.
    std::vector<node> nodes;
};

namespace
{
/// @brief Reject cycles in the coordinator-built graph before publishing any nodes.
job_result validate_acyclic(const std::vector<detail::graph_node>& nodes)
{
    std::vector<std::size_t> remaining;
    std::vector<std::size_t> ready;
    remaining.reserve(nodes.size());
    ready.reserve(nodes.size());
    for (std::size_t index = 0; index < nodes.size(); ++index)
    {
        remaining.push_back(nodes[index].remaining);
        if (remaining.back() == 0)
        {
            ready.push_back(index);
        }
    }

    for (std::size_t head = 0; head < ready.size(); ++head)
    {
        for (const auto successor : nodes[ready[head]].successors)
        {
            if (--remaining[successor] == 0)
            {
                ready.push_back(successor);
            }
        }
    }

    if (ready.size() != nodes.size())
    {
        const auto blocked = std::find_if(remaining.begin(), remaining.end(),
                                          [](std::size_t count)
                                          {
                                              return count != 0;
                                          });
        const auto index = static_cast<std::size_t>(blocked - remaining.begin());
        return job_result::failure(job_failure{job_errc::dependency_cycle, 0, index + 1});
    }

    return job_result::success();
}
} // namespace

/// @brief Create an empty coordinator-owned graph builder or move an existing builder.
job_graph::job_graph() : impl_{std::make_unique<impl>()}
{
}

/// @brief Release job graph resources and complete its scoped cleanup.
job_graph::~job_graph() = default;
/// @brief Create an empty coordinator-owned graph builder or move an existing builder.
job_graph::job_graph(job_graph&&) noexcept = default;
/// @brief Transfer graph-builder state while preserving its builder-local node identities.
job_graph& job_graph::operator=(job_graph&&) noexcept = default;

/// @brief Add a named callback to the coordinator-owned graph builder and return its builder-local
/// identity.
job_id job_graph::add(std::string name, job_callback callback)
{
    if (!impl_)
    {
        return job_id{job_errc::invalid_builder};
    }

    if (name.empty() || !callback)
    {
        return job_id{name.empty() ? job_errc::invalid_name : job_errc::invalid_callback};
    }

    const auto index = impl_->nodes.size();
    impl_->nodes.push_back({std::move(name), std::move(callback), {}});
    job_id result;
    result.owner_ = impl_->identity;
    result.index_ = index;
    return result;
}

/// @brief Add a prerequisite edge; reject foreign IDs and leave repeated edges harmless.
job_result job_graph::precedes(const job_id& prerequisite, const job_id& dependent)
{
    if (!impl_)
    {
        return job_result::failure(job_failure{job_errc::invalid_builder});
    }

    if (prerequisite.owner_ != impl_->identity || dependent.owner_ != impl_->identity ||
        prerequisite.index_ >= impl_->nodes.size() || dependent.index_ >= impl_->nodes.size())
    {
        return job_result::failure(job_failure{job_errc::invalid_handle});
    }

    auto& successors = impl_->nodes[prerequisite.index_].successors;
    if (std::find(successors.begin(), successors.end(), dependent.index_) == successors.end())
    {
        successors.push_back(dependent.index_);
    }

    return job_result::success();
}

/// @brief Count snapshot nodes and edges without allocating scheduler storage.
result<std::size_t, job_failure> job_graph::admission_records() const noexcept
{
    /// @brief Retain the first failed edge registration instead of a partial count.
    using counted = result<std::size_t, job_failure>;
    if (!impl_)
    {
        return counted::failure(job_failure{job_errc::invalid_builder});
    }

    // An empty execution still retains its aggregate completion state.
    auto count = std::max(std::size_t{1}, impl_->nodes.size());
    for (const auto& node : impl_->nodes)
    {
        if (node.successors.size() > std::numeric_limits<std::size_t>::max() - count)
        {
            return counted::failure(job_failure{job_errc::record_overflow});
        }

        count += node.successors.size();
    }

    return counted::success(count);
}

/// @brief Validate and copy graph callbacks/topology before publication.
graph_handle job_graph::snapshot() const
{
    if (!impl_)
    {
        return graph_handle{job_failure{job_errc::invalid_builder}};
    }

    auto state = std::make_shared<detail::graph_state>();
    state->identity = impl_->identity;
    state->nodes.resize(impl_->nodes.size());
    state->propagation.resize(impl_->nodes.size());
    for (std::size_t index = 0; index < impl_->nodes.size(); ++index)
    {
        const auto& source = impl_->nodes[index];
        auto& node = state->nodes[index];
        node.name = source.name;
        node.successors = source.successors;
        for (const auto successor : source.successors)
        {
            ++state->nodes[successor].remaining;
        }

        if (!state->pending.emplace_back())
        {
            return graph_handle{job_failure{job_errc::storage_exhausted}};
        }

        node.entry = state->pending.last();
        node.entry->callback = source.callback;
        node.entry->index = index;
    }

    const auto validation = validate_acyclic(state->nodes);
    if (const auto* rejected = validation.error_if())
    {
        return graph_handle{*rejected};
    }

    return graph_handle{std::move(state)};
}

/// @brief Create an empty handle or retain one accepted sealed-graph execution.
graph_handle::graph_handle(std::shared_ptr<detail::graph_state> state) : state_{std::move(state)}
{
}

/// @brief Reject invalid IDs before reading the synchronized snapshot.
std::optional<job_status> graph_handle::status(const job_id& job) const
{
    if (!state_ || job.owner_ != state_->identity || job.index_ >= state_->nodes.size())
    {
        return std::nullopt;
    }

    const std::lock_guard lock{state_->mutex};
    return state_->nodes[job.index_].status;
}

/// @brief Graph topology and names stay immutable after snapshot publication.
std::string_view graph_handle::failure_name(const job_id& job) const
{
    const auto result = outcome(job);
    if (const auto* cause = result.error_if(); cause && cause->origin)
    {
        return state_->nodes[cause->origin - 1].name;
    }

    return {};
}

/// @brief A skipped node reports its blocking cause after all prerequisites join.
job_result graph_handle::outcome(const job_id& job) const
{
    if (!state_ || job.owner_ != state_->identity || job.index_ >= state_->nodes.size())
    {
        return job_result::failure(job_failure{job_errc::invalid_handle});
    }

    const std::lock_guard lock{state_->mutex};
    const auto& node = state_->nodes[job.index_];
    if (node.status == job_status::pending || node.status == job_status::ready ||
        node.status == job_status::running)
    {
        return job_result::failure(job_failure{job_errc::not_ready});
    }

    return node.error ? job_result::failure(*node.error) : job_result::success();
}
} // namespace atlas::jobs
