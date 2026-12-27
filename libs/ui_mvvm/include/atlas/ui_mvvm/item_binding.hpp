/**
 * @file
 * @brief Compiled typed item-field conversion independent of widget realization.
 */
#pragma once
#include <atlas/ui_mvvm/binding_session.hpp>
#include <optional>

namespace atlas::ui_mvvm
{
/// @brief Convert a captured scalar to the same checked UI property domain as ordinary bindings.
std::optional<ui::property_value> convert_property(const mvvm::value& value, ui::property property);
/// @brief Convert an explicit reverse demand without silent type coercion or integer truncation.
std::optional<mvvm::value> convert_value(ui::property_value value, mvvm::value_type type,
                                         ui::property property);

/// @brief Immutable compiled binding; the caller validates its entry ticket before reverse use.
class item_binding
{
  public:
    /// @brief Resolve field/type once and validate the explicit absent value eagerly.
    item_binding(const mvvm::schema& schema, mvvm::collection_handle collection,
                 const binding_definition& definition, mvvm::value absent);
    /// @brief Read a captured record or convert the explicit absent value without a fake key.
    std::optional<ui::property_value> read(const mvvm::collection_view& source,
                                           std::optional<mvvm::item_handle> item) const;
    /// @brief Validate current insertion identity and queue one typed edit on the owner.
    bool write_back(mvvm::view_model& model, mvvm::item_handle item,
                    ui::property_value value) const;

    [[nodiscard]] bool valid() const noexcept
    {
        return valid_;
    } ///< Mode, source and fallback agreed.

  private:
    bool valid_ = false;            ///< Construction succeeded.
    mvvm::item_field_handle field_; ///< Resolved collection field identity.
    ui::property property_;         ///< Validated UI destination type/domain.
    binding_mode mode_;             ///< Explicit reverse permission.
    mvvm::value absent_;            ///< Typed value used only when the record is absent.
};
} // namespace atlas::ui_mvvm
