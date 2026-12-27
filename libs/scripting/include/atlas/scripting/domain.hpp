/**
 * @file
 * @brief Shared owner-thread Lua domains with catalog sources and validated instances.
 */
#pragma once
#include <atlas/scripting/callables.hpp>
#include <atlas/scripting/session.hpp>

namespace atlas::scripting
{
/// @brief Rejections leave message order, byte counters and frame state untouched.
enum class message_error : std::uint8_t
{
    destination, ///< Stale, disabled or unavailable target.
    frame,       ///< Not the admitted frame.
    sequence,    ///< Non-increasing message identity.
    payload,     ///< Invalid handler name, scalar type or payload.
    capacity     ///< Pending or text budget exhausted.
};

/// @brief Admission publishes one message or an explicit refusal.
using message_result = atlas::result<void, message_error>;

/// @brief Immutable revision supplied by an external catalog/streamer; no file access is implied.
struct source_asset
{
    std::string identity;       ///< Stable catalog identity within the domain.
    std::uint64_t revision = 0; ///< Strictly increasing nonzero revision per identity.
    std::string source_name;    ///< Stable authoring path prefixed with Lua's file marker.
    std::string text;           ///< Owned text bytes supplied by the storage boundary.
};

/// @brief Route one typed Event to a named handler on the owning behavior instance.
struct event_route
{
    std::string context; ///< Registered model context that emits the Event.
    std::string event;   ///< Schema Event name.
    std::string handler; ///< Function in the loaded behavior's handler table.
};

/// @brief Bind a behavior revision to one named model context without a per-model native class.
struct behavior_spec
{
    std::string source;                ///< Catalog identity of the behavior entry source.
    std::string context;               ///< Registered ViewModel name.
    std::vector<event_route> events{}; ///< Ordered authored routes retained across lifecycle edits.
    std::vector<std::string> required_handlers{}; ///< Direct calls admitted on load and reload.
};

/// @brief Nonreused domain/registration identity and generation checked before Lua access.
struct instance_handle
{
    std::uint64_t domain = 0;     ///< Nonzero domain lifetime identity.
    std::uint64_t sequence = 0;   ///< Nonreused registration identity.
    std::uint64_t generation = 0; ///< Reload generation; zero is never live.
    bool operator==(const instance_handle&) const = default; ///< All identity components matter.
};

/// @brief Owned native work retains its original instance identity and weak result transport.
struct instance_work
{
    instance_handle instance; ///< Original instance/generation; never a Lua reference.
    work_request work; ///< Worker-safe values and cancellation from the originating instance.
};

/// @brief Coordinator-to-domain ingress; no Lua object crosses an interpreter boundary.
struct domain_message
{
    instance_handle destination;        ///< Exact domain, instance and generation.
    std::uint64_t sequence = 0;         ///< Strictly increasing ingress sequence.
    std::uint64_t frame = 0;            ///< Exact admitted logical frame.
    std::string handler;                ///< Receiver event vocabulary.
    std::vector<mvvm::value> arguments; ///< Owned typed scalars/snapshots.
};

/// @brief Domain observations; Lua bytes aggregate all instances, excluding host metadata.
struct domain_statistics
{
    std::uint64_t frame = 0;        ///< Last admitted logical frame.
    std::size_t instances = 0;      ///< Retained behavior registrations.
    std::size_t enabled = 0;        ///< Active behavior registrations.
    std::size_t interpreters = 0;   ///< At most one physical interpreter.
    std::size_t lua_bytes = 0;      ///< Requested live Lua allocation bytes.
    std::size_t lua_peak_bytes = 0; ///< Peak aggregate Lua allocation bytes.
};

/// @brief Inexpensive synchronous capability implemented by a consuming project/add-on.
class synchronous_service
{
  public:
    virtual ~synchronous_service() = default; ///< Release on the owner after instance retirement.
    virtual service_result
    invoke(std::span<const mvvm::value>
               arguments) = 0; ///< Return owned scalars; heavy work belongs in requests.
};

/// @brief Exact scalar protocol around a project-provided synchronous capability.
struct service_definition
{
    std::string name;                                    ///< Stable capability identity.
    std::vector<mvvm::value_type> parameters;            ///< At most 32 exact argument types.
    std::vector<mvvm::value_type> results;               ///< At most 32 exact result types.
    std::shared_ptr<synchronous_service> implementation; ///< Retained owner-thread implementation.
};

/// @brief Independent UI/application lifetime; one interpreter, many isolated behavior contexts.
class domain
{
  public:
    explicit domain(
        session_limits limits = {}, std::shared_ptr<std::pmr::memory_resource> memory = {},
        diagnostics::services destinations = {},
        script_diagnostics_options script_diagnostics = {}); ///< Retain bounded infrastructure.
    ~domain();                      ///< Shut down on the coordinator, outside event dispatch.
    domain(const domain&) = delete; ///< One interpreter owner.
    domain& operator=(const domain&) = delete; ///< No shared mutable domain aliases.
    [[nodiscard]] bool valid() const noexcept; ///< Healthy owner and accepted configuration.
    bool bind_context(
        std::string name,
        std::shared_ptr<mvvm::view_model> model); ///< Register before creating dependent instances.
    /// @brief Retire this context's behaviors/work and model ownership without callbacks;
    /// idempotent after shutdown.
    bool release_context(std::string_view name);
    /// @brief Reject malformed, duplicate and stale sources before publishing a new snapshot.
    script_result<void> try_register_source(source_asset source) noexcept;
    bool register_source(source_asset source); ///< Admit immutable monotonically versioned bytes.
    bool register_service(service_definition service); ///< Register a typed project capability.
    /// @brief Register a bounded native producer; duplicate IDs never override another origin.
    bool register_action(callable_origin origin, callable_descriptor descriptor,
                         native_action action);
    /// @brief Register a bounded native predicate with only a read capability.
    bool register_condition(callable_origin origin, callable_descriptor descriptor,
                            native_condition condition);
    /// @brief Discover/replace a module atomically from registered immutable source snapshots.
    bool load_callable_module(callable_module module);
    /// @brief Retire a registration and invalidate its bound work without reusing its generation.
    bool remove_callable(std::string_view id);
    /// @brief Copy bounded inspector metadata; discovery does not execute registered functions.
    [[nodiscard]] std::vector<callable_descriptor> callable_descriptors() const;
    /// @brief Resolve names once; execution uses exact registration/context generation tokens.
    [[nodiscard]] callable_binding bind_callable(std::string_view id, std::string_view context);
    [[nodiscard]] bool
    callable_current(callable_binding binding) const; ///< Owner-only validity check.
    script_result<bool>
    try_evaluate_condition(callable_binding binding,
                           std::span<const mvvm::value> arguments =
                               {}); ///< Distinguish refusal from execution failure.
    bool invoke_action(callable_binding binding,
                       std::span<const mvvm::value> arguments = {}); ///< Stage then admit.
    [[nodiscard]] bool
    evaluate_condition(callable_binding binding,
                       std::span<const mvvm::value> arguments = {}); ///< False on failure.
    [[nodiscard]] condition_evaluation
    evaluate_conditions(const condition_node& expression); ///< Fail-closed bounded AND/NOT.
    [[nodiscard]] std::vector<callable_work>
    take_callable_requests(); ///< Transfer ready owned work descriptions.
    [[nodiscard]] std::vector<callable_result>
    take_callable_results(); ///< Drain ready deterministic prefixes.
    instance_handle
    create(behavior_spec spec); ///< Append one isolated instance in registration order.
    /// @brief Prepare and publish a new behavior only after successful initialization.
    script_result<instance_handle> try_create(const behavior_spec& spec) noexcept;
    instance_handle reload(instance_handle instance); ///< Transactional fresh script state; retire
                                                      ///< old handles/results.
    /// @brief Return the new handle only after successful replacement.
    script_result<instance_handle> try_reload(instance_handle instance) noexcept;
    bool
    remove(instance_handle instance); ///< Retire subscriptions/work and the instance environment.
    bool set_enabled(instance_handle instance,
                     bool enabled); ///< Disable retires subscriptions and pending work.
    /// @brief Preflight all enabled contexts before admitting the shared frame.
    script_result<void> try_begin_frame(std::uint64_t frame) noexcept;
    bool begin_frame(std::uint64_t frame); ///< Models must already have the same healthy frame.

    /// @brief Preserve VM, hook and service causes through the owner admission boundary.
    script_result<std::vector<mvvm::value>>
    try_call(instance_handle instance, std::string_view handler,
             std::span<const mvvm::value> arguments = {},
             std::span<const mvvm::value_type> result_types = {},
             const result_validator& validate = {}) noexcept;
    bool dispatch(std::string_view handler,
                  std::span<const mvvm::value> arguments =
                      {}); ///< Visit enabled instances in deterministic registration order.
    /// @brief Stop at the first failing instance and preserve its protected cause.
    script_result<void> try_dispatch(std::string_view handler,
                                     std::span<const mvvm::value> arguments = {}) noexcept;
    /// @brief Report rejected listener edits after retiring their tentative registrations.
    script_result<void> try_synchronize() noexcept;
    bool synchronize(); ///< Apply script listener changes after all model flushes.
    std::vector<instance_work>
    take_requests(); ///< Transfer value-only native requests with their owner identity.
    /// @brief Require all enabled instances to be healthy before issuing any pending requests.
    script_result<std::vector<instance_work>> try_take_requests() noexcept;
    /// @brief Stop on the first refused result delivery.
    script_result<void> try_deliver_results() noexcept;
    bool deliver_results(); ///< Accept ready per-instance ordered prefixes on the coordinator.
    message_result
    enqueue(domain_message message) noexcept; ///< Admit owner-thread ingress for the current frame.
    bool deliver_messages(); ///< Dispatch in sequence order, dropping retired/disabled targets.
    /// @brief Consume a failed message once and leave the unattempted suffix queued.
    script_result<void> try_deliver_messages() noexcept;
    script_result<void> attach_debugger(
        instance_handle instance,
        debugger_options options) noexcept; ///< Debug a selected execution context in this domain.
    script_result<void> detach_debugger(
        instance_handle instance) noexcept; ///< Retire selected context's development attachment.
    std::optional<statistics>
    inspect(instance_handle instance) const; ///< Observe one validated execution context.
    domain_statistics inspect() const;       ///< Observe aggregate interpreter usage.
    bool shutdown(); ///< Idempotently cancel instances; independent domains remain active.
  private:
    /// @brief Publish an already validated immutable source snapshot.
    void publish_source(source_asset source);
    /// @brief Commit a preflighted frame to enabled sessions.
    void admit_frame(std::uint64_t frame);
    /// @brief Common owner paths use a caller-scoped failure slot for checked operations.
    instance_handle create_candidate(behavior_spec spec, std::optional<script_failure>* failure);
    /// @brief Keep the old generation on failed candidate preparation.
    instance_handle reload_candidate(instance_handle instance,
                                     std::optional<script_failure>* failure);
    /// @brief Visit enabled instances using the selected caller's failure channel.
    void broadcast(std::string_view handler, std::span<const mvvm::value> arguments,
                   std::optional<script_failure>* failure);
    /// @brief Share the ordered queue cursor between checked and legacy dispatch.
    void drain_messages(std::optional<script_failure>* failure);
    /// @brief Install or validate the authored subscriptions for a private behavior generation.
    bool install_event_routes(session& behavior, const behavior_spec& spec, bool active,
                              std::optional<script_failure>* failure);
    class impl; ///< Catalog, instance ordering and the shared physical interpreter.
    std::unique_ptr<impl> impl_; ///< No dependency on UI, renderer, storage or scheduler.
};
} // namespace atlas::scripting
