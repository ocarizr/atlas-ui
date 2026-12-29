/** @file @brief XML fields for editable leaf content. */
#pragma once
#include "xml_fields.hpp"

namespace atlas::ui_content::detail
{
bool read_text_box(pugi::xml_node node, text_box_definition& data,
                   bool rich); ///< Read field and ranges.
bool write_text_box(pugi::xml_node node,
                    const text_box_definition& data); ///< Emit editable defaults.
} // namespace atlas::ui_content::detail
