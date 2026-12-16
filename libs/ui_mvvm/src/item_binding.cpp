/** @file @brief Explicit absent values and generation-checked item reverse demands. */
#include "binding_state.hpp"
#include <atlas/ui_mvvm/item_binding.hpp>

namespace atlas::ui_mvvm
{
/// @brief Reuse the single checked scalar conversion path for compiled entry-local bindings.
ui::property_value convert_property(const mvvm::value& value, ui::property property)
{
    return to_ui(value, property);
}

/// @brief Entry-local model reverse writes obey ordinary binding type/domain rules.
mvvm::value convert_value(ui::property_value value, mvvm::value_type type, ui::property property)
{
    return to_model(std::move(value), type, property);
}

/// @brief Compile schema identity and validate absent values even for initially full sources.
item_binding::item_binding(const mvvm::schema& schema, mvvm::collection_handle collection,
                           const binding_definition& definition, mvvm::value absent)
    : field_(schema.item_field(collection, definition.source)), property_(definition.target),
      mode_(definition.mode), absent_(std::move(absent))
{
    if (mode_ > binding_mode::two_way || schema.item_type(field_) != mvvm::type_of(absent_))
    {
        throw std::invalid_argument("invalid item binding mode or absent type");
    }

    (void)to_ui(absent_, property_);
}

/// @brief Snapshot reads validate the complete item generation, never just its application key.
ui::property_value item_binding::read(const mvvm::collection_view& source,
                                      std::optional<mvvm::item_handle> item) const
{
    return to_ui(item ? source.read(*item, field_) : absent_, property_);
}

/// @brief Reject retired, absent and foreign records before admitting any model side effect.
void item_binding::write_back(mvvm::view_model& model, mvvm::item_handle item,
                              ui::property_value value) const
{
    if (mode_ != binding_mode::two_way)
    {
        throw std::invalid_argument("item binding is not two-way");
    }

    const auto source = model.capture(field_.collection);
    (void)source.read(item, field_);
    const std::array edits{mvvm::collection_edit::set(
        item, field_,
        to_model(std::move(value), model.description().item_type(field_), property_))};
    model.submit(field_.collection, edits);
}
} // namespace atlas::ui_mvvm
