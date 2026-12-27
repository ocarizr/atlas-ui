/**
 * @file
 * @brief Editable ViewModel definitions and immutable validated runtime schemas. */
#pragma once
#include <atlas/diagnostics/services.hpp>
#include <atlas/result/result.hpp>
#include <cstdint>
#include <memory_resource>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace atlas::mvvm
{
/// @brief Closed scalar vocabulary with explicit serialization and binding conversions.
enum class value_type : std::uint8_t
{
    boolean, ///< Logical value.
    integer, ///< Signed 64-bit integer.
    number,  ///< Finite IEEE double.
    text     ///< Owned UTF-8 text.
};
using value = std::variant<bool, std::int64_t, double, std::string>; ///< Owned boundary value.
/// @brief Locate the first malformed UTF-8 or XML-forbidden byte without allocating.
[[nodiscard]] std::optional<std::size_t> invalid_text_byte(std::string_view text) noexcept;
bool validate_text(std::string_view text,
                   std::size_t max_bytes) noexcept; ///< Checked UTF-8/XML text.
value_type type_of(const value& data) noexcept;     ///< Stable variant-to-schema type mapping.

/// @brief Editor-owned field description; changes require compiling a new schema.
struct field_definition
{
    std::string name; ///< Unique field name, resolved once at binding setup.
    value initial;    ///< Typed default; no native class declaration is required.
};

/// @brief Named typed message argument.
struct parameter_definition
{
    std::string name; ///< Unique within this message.
    value_type type;  ///< Required argument type; no implicit conversions.
};

/// @brief Action or event protocol; behavior is supplied by observers or future scripting.
struct signal_definition
{
    std::string name;                               ///< Unique in its action/event namespace.
    std::vector<parameter_definition> parameters{}; ///< Ordered arguments.
};

/// @brief Complete typed item payload in declaration order; keys are nonzero and unique.
struct item_record
{
    std::uint64_t key = 0;       ///< Stable application identity, independent of position.
    std::vector<value> fields{}; ///< Exact schema field count and types.
};

/// @brief Independent collection namespace with a fixed typed item layout.
struct collection_definition
{
    std::string name;                       ///< Resolved once during wiring.
    std::vector<field_definition> fields{}; ///< Item defaults also declare field types.
    std::vector<item_record> items{};       ///< Initial ordered records, possibly empty.
};

/// @brief Checked collection slot shared by instances of one schema.
struct collection_handle
{
    std::uint64_t schema = 0;                                  ///< Compiled schema generation.
    std::uint32_t index = 0;                                   ///< Collection declaration index.
    bool operator==(const collection_handle&) const = default; ///< Full identity.
};

/// @brief Item field resolved within exactly one collection layout.
struct item_field_handle
{
    collection_handle collection; ///< Owning layout identity.
    std::uint32_t index = 0;      ///< Typed field declaration index.
};

/// @brief Serializable editor data, independent of widgets, renderer and native types.
struct definition
{
    std::string name;                                 ///< ViewModel definition identity/name.
    std::vector<field_definition> fields{};           ///< Editable typed default values.
    std::vector<signal_definition> actions{};         ///< Invocable input protocol.
    std::vector<signal_definition> events{};          ///< Explicit output protocol.
    std::vector<collection_definition> collections{}; ///< Typed ordered item state.
};

/// @brief Work and content limits applied before publishing immutable metadata.
struct schema_limits
{
    std::size_t max_fields = 4096;             ///< At most 65536 fields.
    std::size_t max_signals = 1024;            ///< At most 4096 in each signal namespace.
    std::size_t max_parameters = 32;           ///< At most 256 parameters per message.
    std::size_t max_text_bytes = 65536;        ///< At most 1048576 per text value.
    std::size_t max_collections = 256;         ///< At most 4096 collections.
    std::size_t max_collection_items = 4096;   ///< At most 65536 items per snapshot.
    std::size_t max_collection_values = 65536; ///< At most 1048576 values per snapshot.
};

/// @brief Checked slot identity shared by instances of one immutable schema.
struct field_handle
{
    std::uint64_t schema = 0; ///< In-process schema generation, never a serialized asset ID.
    std::uint32_t index = 0;  ///< Definition-order field index.
    bool operator==(const field_handle&) const = default; ///< Compare full slot identity.
};

/// @brief Action namespace slot; cannot be passed as a field/event handle accidentally.
struct action_handle
{
    std::uint64_t schema = 0; ///< Schema generation.
    std::uint32_t index = 0;  ///< Action index.
};

/// @brief Event namespace slot.
struct event_handle
{
    std::uint64_t schema = 0; ///< Schema generation.
    std::uint32_t index = 0;  ///< Event index.
};

namespace detail
{
/// @brief Private immutable schema indexes and offsets.
struct schema_data;
/// @brief Private validated publication helper.
struct schema_builder;
} // namespace detail

/// @brief Shareable immutable compiled metadata; name resolution is outside the update path.
class schema
{
  public:
    [[nodiscard]] bool valid() const noexcept
    {
        return identity() != 0;
    } ///< Only compiled definitions have an identity.

    schema(const schema&) = default; ///< Share immutable metadata, including rvalue arguments.
    schema& operator=(const schema&) = default; ///< Retain validated identity through value copies.
    collection_handle collection(std::string_view name) const; ///< Resolve collection once.
    item_field_handle item_field(collection_handle slot,
                                 std::string_view name) const;           ///< Resolve item field.
    const collection_definition* describe(collection_handle slot) const; ///< Validate collection.
    std::optional<value_type>
    item_type(item_field_handle slot) const; ///< Validate item field identity and type.
    /// @brief Resolve an optional scalar field without requiring the name to exist.
    std::optional<field_handle> find_field(std::string_view name) const noexcept;
    field_handle field(std::string_view name) const;   ///< Checked named field resolution.
    action_handle action(std::string_view name) const; ///< Checked named action resolution.
    event_handle event(std::string_view name) const;   ///< Checked named event resolution.
    /// @brief Validate an action payload before the producer stages a command.
    bool accepts(action_handle slot, std::span<const value> arguments) const noexcept;
    /// @brief Event and action namespaces have independent signatures.
    bool accepts(event_handle slot, std::span<const value> arguments) const noexcept;
    std::optional<value_type>
    type(field_handle slot) const;               ///< Reject foreign/stale/forged handles.
    const definition& describe() const noexcept; ///< Borrow immutable authoring metadata.
    std::uint64_t identity() const noexcept;     ///< Process-local schema generation.
  private:
    friend struct detail::schema_builder; ///< Validated schema publication only.
    friend
        /// @brief Reject invalid definitions with identity zero.
        schema
        compile(const definition&, schema_limits, const diagnostics::services&);
    friend class view_model; ///< Instances share validated typed offsets.
    explicit schema(std::shared_ptr<const detail::schema_data> data); ///< Publish validated data.
    std::shared_ptr<const detail::schema_data> data_; ///< Immutable schema lifetime.
};

/// @brief Semantic rejection during compilation, independent of any wire representation.
enum class schema_errc : std::uint8_t
{
    limits,           ///< Invalid schema budgets.
    name_length,      ///< Missing, oversized or invalid first name byte.
    identifier,       ///< Invalid name spelling.
    duplicate_name,   ///< Duplicate in one name index.
    signal_limit,     ///< Too many signals in a namespace.
    parameter_limit,  ///< Too many parameters in one signature.
    parameter_type,   ///< Unsupported scalar type.
    field_limit,      ///< Too many scalar fields.
    invalid_value,    ///< Missing scalar.
    nonfinite,        ///< Nonfinite number.
    text_limit,       ///< Text exceeds the configured limit.
    invalid_text,     ///< Invalid UTF-8 or forbidden XML scalar.
    collection_limit, ///< Too many collections.
    item_field_limit, ///< Too many scalar and item fields combined.
    item_limit,       ///< Too many initial items or values.
    item_shape,       ///< Zero key or wrong field count.
    item_type,        ///< Field type differs from the declaration.
    duplicate_key,    ///< Repeated item identity.
    identity_limit    ///< All process-local identities have been assigned.
};

/// @brief A checked semantic failure with stable static diagnostic text.
struct schema_error
{
    schema_errc code;    ///< Domain cause.
    const char* message; ///< ASCII diagnostic with static storage.
};

using compilation = result<schema, schema_error>; ///< Only complete metadata can be published.

/// @brief Compile without unwinding for definition errors or exhausted schema budgets.
[[nodiscard]] compilation try_compile(const definition& source, schema_limits limits = {},
                                      const diagnostics::services& destinations = {});

/// @brief Copy and validate authored/generated definitions into immutable metadata.
schema compile(const definition& source, schema_limits limits = {},
               const diagnostics::services& destinations = {});
///< Validate and copy editor/generated data into one immutable runtime schema.
} // namespace atlas::mvvm
