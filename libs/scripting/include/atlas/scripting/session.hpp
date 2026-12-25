/**
 * @file
 * @brief Owner-thread Lua behavior with deferred model commands and bounded native work mailboxes.
 */
#pragma once
#include <array>
#include <atlas/mvvm/view_model.hpp>
#include <atlas/result/result.hpp>
#include <atlas/scripting/debugger.hpp>
#include <atlas/scripting/diagnostics.hpp>
#include <functional>
#include <optional>
#include <stop_token>

namespace atlas::scripting
{
/// @brief Stable application errors without borrowed diagnostic text or VM references.
enum class service_error : std::uint8_t
{
    rejected,    ///< Invalid operation or missing authority.
    unavailable, ///< Required application capability is offline.
    capacity,    ///< The bounded application mailbox cannot accept another operation.
    failed       ///< Unexpected implementation failure.
};

/// @brief Distinct causes selected by the protected boundary, independent of Lua error text.
enum class script_error : std::uint8_t
{
    host,              ///< Invalid input, owner, lifecycle, binding or admission failure.
    lua,               ///< Script compilation or execution failed.
    instruction_limit, ///< The owned instruction hook exhausted the budget.
    memory,            ///< Lua could not allocate interpreter storage.
    service            ///< A synchronous project capability failed.
};

/// @brief Allocation-free cause copied before restoring the shared interpreter.
struct script_failure
{
    script_error code = script_error::host;        ///< Primary origin.
    service_error service = service_error::failed; ///< Meaningful only for a service failure.
    std::array<char, 192>
        diagnostic{};     ///< Bounded owned prefix even when a candidate VM is retired.
    std::size_t size = 0; ///< Active diagnostic bytes, including embedded NULs.

    /// @brief Preserve a short diagnostic before stack restoration without allocating.
    void describe(std::string_view text) noexcept;

    /// @brief Borrow the diagnostic for this failure's lifetime.
    std::string_view message() const noexcept
    {
        return std::string_view{diagnostic.data(), diagnostic.size()}.substr(0, size);
    }
};

/// @brief Checked owner operations own their successful payload or a bounded failure.
template <class T> using script_result = atlas::result<T, script_failure>;
/// @brief A service returns only owned scalar values or an explicit application error.
using service_result = atlas::result<std::vector<mvvm::value>, service_error>;

/// @brief Return false to reject returned protocol values before any script demands are admitted.
using result_validator = std::function<bool(std::span<const mvvm::value>)>;

/// @brief A worker may retry a rejected payload without consuming its ticket.
enum class completion_error : std::uint8_t
{
    payload, ///< Invalid argument count, nonfinite number or malformed text.
    capacity ///< The text or pending byte budget cannot accept this payload.
};

/// @brief Compile Lua without running it and read leading `---@atlas-handler` declarations.
[[nodiscard]] std::optional<std::vector<std::string>>
declared_event_handlers(std::string_view source);

namespace detail
{
class mailbox; ///< Thread-safe completion transport; never contains a Lua state.
}

/// @brief Bounded native work description; workers only see owned values and cancellation.
class work_request
{
  public:
    std::uint64_t id = 0; ///< Session generation-local identity, never a Lua reference.
    std::string name;     ///< Host-registered operation vocabulary.
    std::vector<mvvm::value> arguments; ///< Owned immutable-by-convention job inputs.
    std::stop_token cancellation;       ///< Requested on reload, failure or shutdown.
    /// @brief Report payload rejection separately from a stale or already consumed ticket.
    [[nodiscard]] result<bool, completion_error>
    try_complete(std::span<const mvvm::value> values = {}, bool success = true) const;
    /// @brief Submit exactly one bounded result without touching the interpreter.
    bool complete(std::span<const mvvm::value> values = {}, bool success = true) const;
    ///< Thread-safe single acceptance; false for rejected, stale or duplicate work.
  private:
    friend class session; ///< Only admitted session requests receive transport access.
    friend class domain;  ///< Registered actions use the same generation-safe transport.
    std::weak_ptr<detail::mailbox> destination_; ///< Does not extend VM/session lifetime.
    std::uint64_t ticket_ = 0; ///< Immutable transport identity, independent of public metadata.
};

/// @brief Per-session and per-call bounds; Lua C library work is not wall-clock preemptible.
struct session_limits
{
    std::size_t max_memory_bytes = std::size_t{4} * 1024 * 1024; ///< Lua live bytes, cap 64 MiB.
    std::size_t max_source_bytes = 262144;                       ///< Text-only source, cap 1 MiB.
    std::size_t max_commands = 64;                               ///< Per-call demands, cap 4096.
    std::size_t max_text_bytes = 65536; ///< Per-call command/input/result text, cap 1 MiB.
    std::size_t max_pending_work = 64;  ///< Session-wide native work entries, cap 1024.
    std::size_t max_pending_bytes = std::size_t{4} * 1024 * 1024; ///< Retained payload, cap 64 MiB.
    std::uint32_t max_calls = 256;           ///< Per-frame VM calls, cap 65536.
    std::uint32_t max_instructions = 100000; ///< Per protected call including nested script code.
    std::function<bool(std::size_t)> admit_storage{}; ///< Optional Lua allocation admission gate.
};

/// @brief Owner observations; byte accounting excludes host command payloads and vendor heaps.
struct statistics
{
    std::uint64_t frame = 0;        ///< Current frame selected by the composition root.
    std::uint32_t calls = 0;        ///< Attempted calls in the current frame.
    std::size_t lua_bytes = 0;      ///< Current requested Lua allocation bytes.
    std::size_t lua_peak_bytes = 0; ///< Peak live Lua bytes for the current generation.
    std::size_t pending_work = 0;   ///< Includes issued/completed work awaiting owner acceptance.
    bool failed = false;            ///< Reload required; model committed state is retained.
};

/// @brief One logical Lua behavior/model; a domain can share its physical interpreter.
class session
{
  public:
    explicit session(
        std::shared_ptr<mvvm::view_model> model, session_limits limits = {},
        std::shared_ptr<std::pmr::memory_resource> memory = {},
        diagnostics::services destinations = {},
        script_diagnostics_options script_diagnostics = {}); ///< Retain infrastructure.
    ~session(); ///< Cancel transport and release observers/VM on the owner, outside callbacks.
    session(const session&) = delete;            ///< A Lua stack has one execution owner.
    session& operator=(const session&) = delete; ///< No mutable VM aliases.
    [[nodiscard]] bool valid() const noexcept;   ///< Healthy owner and accepted configuration.
    bool load(std::string_view source,
              std::string_view source_name = "behavior"); ///< Named text load.
    /// @brief On failure the previous generation retains all work and subscriptions.
    script_result<void> try_load(std::string_view source,
                                 std::string_view source_name = "behavior") noexcept;
    static bool
    debugger_available() noexcept; ///< Compiled development capability; false in shipping.
    script_result<void> attach_debugger(
        debugger_options options) noexcept; ///< Attach after load, outside frame callbacks.
    script_result<void>
    detach_debugger() noexcept; ///< Disconnect without exposing debug APIs to application scripts.
    bool begin_frame(std::uint64_t frame); ///< Require the matching healthy model frame.

    /// @brief Run a producer with typed failure reporting and the same admission rules.
    script_result<std::vector<mvvm::value>>
    try_call(std::string_view handler, std::span<const mvvm::value> arguments = {},
             std::span<const mvvm::value_type> result_types = {},
             const result_validator& validate = {}) noexcept;
    std::uint64_t watch(mvvm::field_handle field, std::string_view handler); ///< Compile observer.
    std::uint64_t watch(mvvm::action_handle action,
                        std::string_view handler);                           ///< Compile observer.
    std::uint64_t watch(mvvm::event_handle event, std::string_view handler); ///< Compile observer.
    bool unwatch(std::uint64_t token); ///< Idempotent owner cleanup, including during callbacks.
    bool synchronize(); ///< Apply script-created listener edits outside model flushes.
    script_result<std::vector<work_request>>
    try_take_requests();                       ///< Checked issuance of pending work.
    std::vector<work_request> take_requests(); ///< Transfer unissued native work at owner boundary.
    bool deliver_results();     ///< Deliver ready submission-order prefix to optional on_result.
    bool shutdown();            ///< Idempotent cancellation; no script execution or worker join.
    statistics inspect() const; ///< Owner-only observations.
  private:
    /// @brief Deliver the completed prefix through either the checked or legacy boundary.
    void drain_results(std::optional<script_failure>* failure);
    /// @brief Share candidate preparation between session and domain reload.
    void load_candidate(std::string_view source, std::string_view source_name,
                        std::optional<script_failure>* failure);
    friend class domain; ///< Domain composition shares the physical interpreter, not public Lua
                         ///< state.
    class impl; ///< Private Lua C++ linkage, protected trampoline and serial command staging.
    std::shared_ptr<impl> impl_; ///< Observers borrow weakly to avoid ownership cycles.
};
} // namespace atlas::scripting
