/** @file @brief Resolve exact ViewModel asset revisions via XML or prepared factories. */
#include "model_sources.hpp"
#include "document_validation.hpp"
#include "storage.hpp"
#include <atlas/mvvm_content/document.hpp>

namespace atlas::ui_content::detail
{
namespace
{
using factory_map = std::map<assets::asset_id, prepared_model>; ///< Indexed prepared candidates.
using schema_map = std::map<assets::asset_id, prepared_model_schema>; ///< Indexed schema inputs.

/// @brief Validate borrowed prepared schema entries before creating any instances.
std::optional<schema_map> index_schemas(const construction& options)
{
    if (options.model_schemas.size() > max_models)
    {
        return {};
    }

    schema_map schemas;
    for (const auto& entry : options.model_schemas)
    {
        if (entry.source.type != assets::asset_type::view_model || !entry.value ||
            !entry.revision || !schemas.emplace(entry.source.id, entry).second)
        {
            return {};
        }
    }

    return schemas;
}

/// @brief Reject invalid prepared tables before creating model or script state.
std::optional<factory_map> index_factories(const construction& options)
{
    if (options.factories.size() > max_models)
    {
        return {};
    }

    factory_map factories;
    for (const auto& entry : options.factories)
    {
        if (entry.source.type != assets::asset_type::view_model || !entry.make || !entry.revision ||
            !factories.emplace(entry.source.id, entry).second)
        {
            return {};
        }
    }

    return factories;
}

/// @brief Resolve the model type through the mounted catalog, even for native factories.
std::shared_ptr<mvvm::view_model>
make_model(const model_context& context, const construction& options, const factory_map& factories,
           const schema_map& schemas, std::map<assets::asset_id, mvvm::schema>& parsed)
{
    const auto metadata = options.storage.try_describe(context.source);
    if (!metadata.has_value())
    {
        return {};
    }

    const auto& info = *metadata.value_if();
    const auto factory = factories.find(context.source.id);
    if (factory != factories.end())
    {
        if (factory->second.revision != info.revision)
        {
            return {};
        }

        auto model = factory->second.make({}, options.memory, options.diagnostics);
        if (!model || model->inspect().frame != 0 || model->inspect().failed)
        {
            return {};
        }

        return model;
    }

    if (const auto prepared = schemas.find(info.reference.id); prepared != schemas.end())
    {
        if (prepared->second.revision != info.revision)
        {
            return {};
        }

        return std::make_shared<mvvm::view_model>(*prepared->second.value, mvvm::runtime_limits{},
                                                  options.memory, options.diagnostics);
    }

    auto schema = parsed.find(info.reference.id);
    if (schema == parsed.end())
    {
        const mvvm_content::content_limits limits;
        const auto bytes = acquire(info, limits.max_bytes, options);
        if (!bytes)
        {
            return {};
        }

        const auto definition = mvvm_content::try_parse_xml(*bytes, limits, options.diagnostics);
        if (!definition.has_value())
        {
            return {};
        }

        auto compiled =
            mvvm::try_compile(*definition.value_if(), limits.schema, options.diagnostics);
        if (!compiled.has_value())
        {
            return {};
        }

        schema = parsed.emplace(info.reference.id, std::move(*compiled.value_if())).first;
    }

    return std::make_shared<mvvm::view_model>(schema->second, mvvm::runtime_limits{},
                                              options.memory, options.diagnostics);
}
} // namespace

/// @brief Wrap source failures with both the local context and the persistent ID.
std::optional<model_map> make_models(const document& source, const construction& options)
{
    model_map models;
    std::map<assets::asset_id, mvvm::schema> parsed;
    const auto factories = index_factories(options);
    const auto schemas = index_schemas(options);
    if (!schemas || !factories)
    {
        return {};
    }

    for (const auto& context : source.models)
    {
        auto model = make_model(context, options, *factories, *schemas, parsed);
        if (!model)
        {
            return std::nullopt;
        }

        models.emplace(context.name, std::move(model));
    }

    return models;
}
} // namespace atlas::ui_content::detail
