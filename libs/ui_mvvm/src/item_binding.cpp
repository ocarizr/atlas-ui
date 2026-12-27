/** @file @brief Explicit absent values and generation-checked item reverse demands. */
#include "binding_state.hpp"
#include <atlas/ui_mvvm/item_binding.hpp>

namespace atlas::ui_mvvm
{
/// @brief Reuse the single checked scalar conversion path for compiled entry-local bindings.
std::optional<ui::property_value> convert_property(const mvvm::value& value, ui::property property)
{
    return to_ui(value, property);
}

/// @brief Entry-local model reverse writes obey ordinary binding type/domain rules.
std::optional<mvvm::value> convert_value(ui::property_value value, mvvm::value_type type,
                                         ui::property property)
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
        return;
    }

    valid_ = to_ui(absent_, property_).has_value();
}

/// @brief Snapshot reads validate the complete item generation, never just its application key.
std::optional<ui::property_value> item_binding::read(const mvvm::collection_view& source,
                                                     std::optional<mvvm::item_handle> item) const
{
    if (!valid_)
    {
        return std::nullopt;
    }

    const auto* data = item ? source.read(*item, field_) : &absent_;
    return data ? to_ui(*data, property_) : std::nullopt;
}

/// @brief Reject retired, absent and foreign records before admitting any model side effect.
bool item_binding::write_back(mvvm::view_model& model, mvvm::item_handle item,
                              ui::property_value value) const
{
    if (!valid_ || mode_ != binding_mode::two_way)
    {
        return false;
    }

    const auto source = model.capture(field_.collection);
    const auto type = model.description().item_type(field_);
    if (!type || !source.read(item, field_))
    {
        return false;
    }

    auto converted = to_model(std::move(value), *type, property_);
    if (!converted)
    {
        return false;
    }

    const std::array edits{mvvm::collection_edit::set(item, field_, std::move(*converted))};
    return model.submit(field_.collection, edits);
}
} // namespace atlas::ui_mvvm
