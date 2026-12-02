/** @file @brief Strict shared generation descriptors for XML boundaries and native validation. */
#pragma once
#include "xml_fields.hpp"

namespace atlas::ui_content::detail
{
bool has_generation(const document& source); ///< Whether the document requires extension encoding.
bool has_virtual_generation(const document& source); ///< Exact extent policies require XML v4.
void validate_generation(const document& source);    ///< Names, ownership, item types and policy.
void read_generation_document(pugi::xml_node root,
                              document& source); ///< Read bounded aliases/context.
void write_generation_document(pugi::xml_node root,
                               const document& source);             ///< Persist aliases/context.
void generation_fields(fields& xml, generation_definition& source); ///< Exact capacity vocabulary.
bool read_item_binding(pugi::xml_node node, element& target,
                       const item_context_definition* context); ///< Decode scoped field/presence.
void write_item_bindings(pugi::xml_node node,
                         const element& source); ///< Preserve typed absent values.
} // namespace atlas::ui_content::detail
