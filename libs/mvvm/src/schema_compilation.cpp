/** @file @brief Checked name indexing, schema validation and immutable metadata publication. */
#include "schema_state.hpp"
#include <algorithm>

namespace atlas::mvvm
{
namespace detail
{
/// @brief Only completed schema compilation can publish private immutable metadata.
struct schema_builder
{
    static schema publish(std::shared_ptr<const schema_data> data)
    {
        return schema{std::move(data)};
    } ///< Construct only after the full definition and indexes have been validated.
};
} // namespace detail

namespace
{
/// @brief Build deterministic lookup tables without changing authored declaration order.
template <class T>
detail::rejection names(const std::vector<T>& values,
                        std::vector<std::pair<std::string, std::uint32_t>>& result)
{
    result.reserve(values.size());
    for (std::size_t i = 0; i < values.size(); ++i)
    {
        if (const auto error = detail::check_name(values[i].name))
        {
            return error;
        }

        result.emplace_back(values[i].name, static_cast<std::uint32_t>(i));
    }

    std::sort(result.begin(), result.end());
    if (std::adjacent_find(result.begin(), result.end(),
                           [](const auto& a, const auto& b)
                           {
                               return a.first == b.first;
                           }) != result.end())
    {
        return schema_error{schema_errc::duplicate_name, "duplicate MVVM name"};
    }

    return std::nullopt;
}

/// @brief Signal signatures are bounded and validated before copying a schema.
detail::rejection validate_signals(const std::vector<signal_definition>& signals,
                                   schema_limits limits, std::size_t& maximum)
{
    if (signals.size() > limits.max_signals)
    {
        return schema_error{schema_errc::signal_limit, "MVVM signal limit exhausted"};
    }

    for (const auto& signal : signals)
    {
        if (signal.parameters.size() > limits.max_parameters)
        {
            return schema_error{schema_errc::parameter_limit, "MVVM parameter limit exhausted"};
        }

        maximum = std::max(maximum, signal.parameters.size());
        std::vector<std::pair<std::string, std::uint32_t>> parameters;
        if (const auto error = names(signal.parameters, parameters))
        {
            return error;
        }

        for (const auto& parameter : signal.parameters)
        {
            if (parameter.type > value_type::text)
            {
                return schema_error{schema_errc::parameter_type, "invalid MVVM parameter type"};
            }
        }
    }

    return std::nullopt;
}

/// @brief Compilation is independent of UI, files and a concrete application class.
detail::rejection validate(const definition& source, schema_limits limits,
                           detail::schema_data& data)
{
    if (!limits.max_fields || limits.max_fields > 65536 || !limits.max_signals ||
        limits.max_signals > 4096 || !limits.max_parameters || limits.max_parameters > 256 ||
        !limits.max_collections || limits.max_collections > 4096 || !limits.max_collection_items ||
        limits.max_collection_items > 65536 || !limits.max_collection_values ||
        limits.max_collection_values > 1048576 || !limits.max_text_bytes ||
        limits.max_text_bytes > 1048576)
    {
        return schema_error{schema_errc::limits, "invalid MVVM schema limits"};
    }

    if (const auto error = detail::check_name(source.name))
    {
        return error;
    }

    if (source.fields.size() > limits.max_fields)
    {
        return schema_error{schema_errc::field_limit, "MVVM field limit exhausted"};
    }

    for (const auto* signals : {&source.actions, &source.events})
    {
        if (const auto error = validate_signals(*signals, limits, data.max_arguments))
        {
            return error;
        }
    }

    if (const auto error = names(source.fields, data.fields))
    {
        return error;
    }

    if (const auto error = names(source.actions, data.actions))
    {
        return error;
    }

    if (const auto error = names(source.events, data.events))
    {
        return error;
    }

    for (const auto& field : source.fields)
    {
        if (const auto error = detail::check_value(field.initial, limits.max_text_bytes))
        {
            return error;
        }
    }

    if (source.collections.size() > limits.max_collections)
    {
        return schema_error{schema_errc::collection_limit, "MVVM collection limit exhausted"};
    }

    if (const auto error = names(source.collections, data.collections))
    {
        return error;
    }

    std::size_t total_fields = source.fields.size();
    for (const auto& collection : source.collections)
    {
        if (collection.fields.size() > limits.max_fields - total_fields)
        {
            return schema_error{schema_errc::item_field_limit, "MVVM item field limit exhausted"};
        }

        total_fields += collection.fields.size();
        if (const auto error = names(collection.fields, data.item_fields.emplace_back()))
        {
            return error;
        }

        if (const auto error = detail::check_collection(collection, limits))
        {
            return error;
        }
    }

    return std::nullopt;
}
} // namespace

/// @brief Only publish an identity once every scalar and collection has passed validation.
compilation try_compile(const definition& source, schema_limits limits,
                        const diagnostics::services& destinations)
{
    diagnostics::operation_measurement scope{destinations, {"mvvm.compile", "mvvm.cpu"}};
    auto data = std::make_shared<detail::schema_data>();
    if (const auto error = validate(source, limits, *data))
    {
        scope.fail();
        return compilation::failure(*error);
    }

    data->source = source;
    data->limits = limits;
    const auto id = detail::try_next_identity();
    if (!id)
    {
        scope.fail();
        return compilation::failure(
            schema_error{schema_errc::identity_limit, "MVVM identities exhausted"});
    }

    data->id = *id;
    data->offsets.reserve(source.fields.size());
    for (const auto& field : source.fields)
    {
        data->offsets.push_back(static_cast<std::uint32_t>(
            data->counts[static_cast<std::size_t>(type_of(field.initial))]++));
    }

    return compilation::success(detail::schema_builder::publish(std::move(data)));
}

} // namespace atlas::mvvm
