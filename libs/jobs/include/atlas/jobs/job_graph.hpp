/**
 * @file
 * @brief Coordinator-built DAG snapshots, stable named failures and node ownership.
 */

#pragma once

#include <atlas/jobs/job_result.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace atlas::jobs
{
namespace detail
{
/// @brief Retained immutable graph topology plus synchronized execution results and aggregate
/// completion.
struct graph_state;
/// @brief Internal result retaining an optional numeric cause.
struct job_cause;
} // namespace detail

/// @brief Graph-builder-local identity; default and foreign IDs cannot name accepted nodes.
class job_id
{
  public:
    /// @brief Create an empty builder-local node ID; graph operations reject it until assigned by
    /// add.
    job_id() = default;

    /// @brief Describe builder rejection without allocating or publishing a graph node.
    [[nodiscard]] job_result validation() const noexcept
    {
        return owner_ ? job_result::success() : job_result::failure(job_failure{rejection_});
    }

    /// @brief One-based identity within the graph builder, or zero for an empty ID.
    [[nodiscard]] std::uint64_t id() const noexcept
    {
        return owner_ ? index_ + 1 : 0;
    }

  private:
    explicit job_id(job_errc rejection) noexcept : rejection_{rejection}
    {
    } ///< Rejected addition.

    job_errc rejection_ = job_errc::invalid_handle; ///< Reason for an unassigned identity.
    friend class job_graph;
    friend class graph_handle;
    /// @brief Identity used to reject handles from a different runtime or graph builder.
    std::shared_ptr<const void> owner_;
    /// @brief Builder-local node index validated against the owning graph identity.
    std::size_t index_{0};
};

/// @brief Retained sealed-graph execution state for per-node status and original failures.
/// Copies share the entire snapshot reservation. Waiting does not return capacity while handles
/// or running/retiring graph entries still own the snapshot, including an empty graph result.
class graph_handle
{
  public:
    /// @brief Create an empty handle or retain one accepted sealed-graph execution.
    graph_handle() = default;

    /// @brief Distinguish a rejected snapshot from an accepted empty graph.
    [[nodiscard]] job_result admission() const noexcept
    {
        return state_ ? job_result::success() : job_result::failure(rejection_);
    }

    /// @brief Empty for unknown or foreign nodes. Terminal status publishes immutable results.
    ///
    /// @param job Handle/ID belonging to this runtime or graph builder.
    [[nodiscard]] std::optional<job_status> status(const job_id& job) const;
    /// @brief Read a terminal result or report an invalid or unfinished node without waiting.
    [[nodiscard]] job_result outcome(const job_id& job) const;
    /// @brief Borrow the selected failure name, including for skipped nodes.
    /// Empty for unknown, unfinished or successful nodes. Retain the graph while using the name.
    [[nodiscard]] std::string_view failure_name(const job_id& job) const;

  private:
    friend class job_system;
    /// @brief Create an empty handle or retain one accepted sealed-graph execution.
    explicit graph_handle(std::shared_ptr<detail::graph_state> state);
    friend class job_graph;

    /// @brief Reject before publication without retaining callback captures or a lease.
    explicit graph_handle(job_failure rejection) noexcept : rejection_{rejection}
    {
    }

    job_failure rejection_{job_errc::invalid_handle}; ///< Cause available without a snapshot.
    /// @brief Retained execution result/state used by this handle or adapter.
    std::shared_ptr<detail::graph_state> state_;
};

/// Build on one coordinator. submit_graph(graph) validates and snapshots the graph;
/// later edits or destruction of this builder do not change accepted executions.
class job_graph
{
  public:
    /// @brief Create an empty coordinator-owned graph builder or move an existing builder.
    job_graph();
    /// @brief Release job graph resources and complete its scoped cleanup.
    ~job_graph();
    /// @brief Create an empty coordinator-owned graph builder or move an existing builder.
    job_graph(job_graph&&) noexcept;
    /// @brief Transfer the owned state and leave the moved-from object safely destructible.
    job_graph& operator=(job_graph&&) noexcept;
    /// @brief Create an empty coordinator-owned graph builder or move an existing builder.
    job_graph(const job_graph&) = delete;
    /// @brief Disable copy construction/assignment to preserve unique lifecycle ownership.
    job_graph& operator=(const job_graph&) = delete;

    /// @brief Add a named callback to the coordinator-owned graph builder and return its
    /// builder-local identity.
    ///
    /// @param name Case-sensitive diagnostic or metric name; metric names must be nonempty bounded
    /// UTF-8.
    /// @param callback User work retained by the graph/legacy submission; it must terminate without
    /// worker-side waits.
    job_id add(std::string name, job_callback callback);
    /// Repeated edges are harmless. Foreign/default IDs are rejected immediately.
    [[nodiscard]] job_result precedes(const job_id& prerequisite, const job_id& dependent);

  private:
    friend class job_system;
    /// @brief Private implementation state; callers interact through the enclosing public API.
    struct impl;
    /// @brief Owned private implementation storage; destruction follows the enclosing lifecycle
    /// contract.
    std::unique_ptr<impl> impl_;
    /// @brief Validate and copy graph callbacks/topology before any accepted node is published.
    [[nodiscard]] graph_handle snapshot() const;
    /// @brief Count snapshot records; an empty graph still reserves one aggregate result.
    [[nodiscard]] result<std::size_t, job_failure> admission_records() const noexcept;
};
} // namespace atlas::jobs
