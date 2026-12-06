/**
 * @file
 * @brief Unique thread ownership and mailbox retirement on owner exit.
 */

#pragma once

#include "priority_queue.hpp"

namespace atlas::jobs::detail
{
class coordinator_waiter; ///< Borrowed pending task wait owned by the origin coordinator.

/// @brief Origin-thread notification queue with explicit owner-exit and affine delivery state.
struct callback_mailbox
{
    /// @brief Owned weighted ready queues for notifications bound to this origin.
    priority_queue ready;
    /// @brief Prepared ready entries temporarily detached during mailbox retirement.
    ready_queue transfer;
    /// @brief Prepared entries retained while origin-affine callbacks execute.
    ready_queue executing;
    /// @brief Fixed before worker startup; selects worker rather than coordinator delivery signals.
    bool worker_owned{false};
    /// @brief Whether the origin mailbox can no longer accept or deliver notifications.
    bool closed{false};
    /// @brief Pending task wait to signal when the origin receives an affine callback.
    coordinator_waiter* waiting{nullptr};
    /// @brief The origin currently waits for pool drain instead of a specific task.
    bool idle_waiting{false};
};
} // namespace atlas::jobs::detail
