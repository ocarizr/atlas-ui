/**
 * @file
 * @brief Authored generation policy and typed widget item contracts shared by XML/native data.
 */
#pragma once
#include <atlas/assets/catalog.hpp>
#include <atlas/ui_content/item_generation.hpp>
#include <atlas/ui_mvvm/binding_session.hpp>

namespace atlas::ui_content
{
/// @brief Document-local alias for one reusable typed widget source.
struct entry_template_reference
{
    std::string name;         ///< Alias resolved by a generation declaration.
    assets::asset_ref source; ///< Catalog type must be widget.
};

/// @brief Widget-local item schema independent of a particular model instance.
struct item_context_definition
{
    std::string name;                               ///< Explicit namespace used by item bindings.
    std::vector<mvvm::parameter_definition> fields; ///< Required source field names and types.
};

/// @brief One root or descendant property compiled against its entry's immutable capture.
struct item_property_binding
{
    std::string context;                 ///< Widget-local item context, never a scalar model name.
    ui_mvvm::binding_definition binding; ///< Typed field, property and explicit direction.
    mvvm::value absent = false; ///< Explicit absence presentation, validated against the contract.
    bool presence = false;      ///< Bind record presence instead of reading an item field.
};

/// @brief Homogeneous source selection is independent of the host's geometric panel policy.
struct generation_definition
{
    std::string entry_template; ///< Document-local widget alias.
    std::string model;          ///< Document-local source model.
    std::string collection;     ///< Typed source collection name.
    generation_policy policy;   ///< Dynamic/fixed capacity and explicit empty behavior.
};
} // namespace atlas::ui_content
