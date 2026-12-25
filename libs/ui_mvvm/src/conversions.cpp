/** @file @brief Explicit loss-checked conversion between model scalars and UI properties. */
#include "binding_state.hpp"
#include <cmath>
#include <limits>
#include <stdexcept>

namespace atlas::ui_mvvm
{
namespace
{
/// @brief Property domains are checked before any model demand/UI command is published.
bool domain(float number, ui::property property)
{
    if (!std::isfinite(number) || number < 0 || (property == ui::property::opacity && number > 1))
    {
        return false;
    }

    return true;
}

/// @brief UI floats must fit the source integer domain without truncation or overflow.
std::optional<std::int64_t> integer(float number)
{
    const auto widened = static_cast<double>(number);
    if (!std::isfinite(number) || std::trunc(widened) != widened ||
        widened >= 9223372036854775808.0 || widened < -9223372036854775808.0)
    {
        return std::nullopt;
    }

    return static_cast<std::int64_t>(number);
}
} // namespace

/// @brief Numeric bindings reject silent float overflow and integer precision loss.
std::optional<ui::property_value> to_ui(const mvvm::view_model& model, mvvm::field_handle field,
                                        ui::property property)
{
    const auto value = model.read(field);
    return value ? to_ui(*value, property) : std::nullopt;
}

/// @brief Captured item values and scalar model values share conversion and domain validation.
std::optional<ui::property_value> to_ui(const mvvm::value& value, ui::property property)
{
    const auto type = mvvm::type_of(value);
    if (property == ui::property::text)
    {
        if (type != mvvm::value_type::text)
        {
            return std::nullopt;
        }

        const auto& text = std::get<std::string>(value);
        if (!mvvm::validate_text(text, 4096))
        {
            return std::nullopt;
        }

        return std::make_shared<const std::string>(text);
    }

    if (property == ui::property::visible)
    {
        if (type != mvvm::value_type::boolean)
        {
            return std::nullopt;
        }

        return std::get<bool>(value);
    }

    if (property > ui::property::visible)
    {
        return std::nullopt;
    }

    float result{};
    if (type == mvvm::value_type::integer)
    {
        const auto source = std::get<std::int64_t>(value);
        result = static_cast<float>(source);
        if (integer(result) != source)
        {
            return std::nullopt;
        }
    }
    else if (type == mvvm::value_type::number)
    {
        const auto source = std::get<double>(value);
        if (std::abs(source) > std::numeric_limits<float>::max())
        {
            return std::nullopt;
        }

        result = static_cast<float>(source);
    }
    else
    {
        return std::nullopt;
    }

    if (!domain(result, property))
    {
        return std::nullopt;
    }

    return result;
}

/// @brief Reverse binding has no implicit boolean/string conversions or automatic-size sentinel.
std::optional<mvvm::value> to_model(ui::property_value value, mvvm::value_type type,
                                    ui::property property)
{
    if (property == ui::property::text)
    {
        return std::nullopt;
    }

    if (property == ui::property::visible)
    {
        if (type != mvvm::value_type::boolean || !std::holds_alternative<bool>(value))
        {
            return std::nullopt;
        }

        return std::get<bool>(value);
    }

    if (!std::holds_alternative<float>(value))
    {
        return std::nullopt;
    }

    const auto number = std::get<float>(value);
    if (!domain(number, property))
    {
        return std::nullopt;
    }

    if (type == mvvm::value_type::integer)
    {
        return integer(number);
    }

    if (type == mvvm::value_type::number)
    {
        return static_cast<double>(number);
    }

    return std::nullopt;
}
} // namespace atlas::ui_mvvm
