/** @file @brief Finite value kernels and deterministic caller-clock interactions. */
#include <algorithm>
#include <atlas/input/processors.hpp>
#include <cmath>
#include <limits>

namespace atlas::input
{
namespace
{
/// @brief Intermediate double arithmetic cannot publish nonfinite float components.
std::optional<input_value> checked(double x, double y)
{
    if (!std::isfinite(x) || !std::isfinite(y) || std::abs(x) > std::numeric_limits<float>::max() ||
        std::abs(y) > std::numeric_limits<float>::max())
    {
        return std::nullopt;
    }

    return input_value{static_cast<float>(x), static_cast<float>(y)};
}
} // namespace

/// @brief Construction rejects nonfinite policy before it can enter an action map.
scale_modifier::scale_modifier(input_value factors) : factors_(factors)
{
}

/// @brief Validate the immutable parameters before admitting this policy.
bool scale_modifier::valid() const noexcept
{
    return std::isfinite(factors_.x) && std::isfinite(factors_.y);
}

/// @brief Scalar/button input can be weighted into a 2D composite by an axis modifier.
std::optional<input_value> scale_modifier::apply(input_value value) const noexcept
{
    return checked(static_cast<double>(value.x) * factors_.x,
                   static_cast<double>(value.y) * factors_.y);
}

/// @brief Direction weights are independent from keyboard/device codes.
axis_modifier::axis_modifier(input_value direction) : direction_(direction)
{
}

/// @brief Validate the immutable parameters before admitting this policy.
bool axis_modifier::valid() const noexcept
{
    return std::isfinite(direction_.x) && std::isfinite(direction_.y);
}

/// @brief Positive/negative directions form deterministic scalar-key composites.
std::optional<input_value> axis_modifier::apply(input_value value) const noexcept
{
    return checked(static_cast<double>(value.x) * direction_.x,
                   static_cast<double>(value.x) * direction_.y);
}

/// @brief A zero-sized deadzone is valid; a radius of one cannot be remapped safely.
deadzone_modifier::deadzone_modifier(float radius) : radius_(radius)
{
}

/// @brief Validate the immutable parameters before admitting this policy.
bool deadzone_modifier::valid() const noexcept
{
    return std::isfinite(radius_) && radius_ >= 0 && radius_ < 1;
}

/// @brief Radial remapping preserves direction and clamps excessive magnitude.
std::optional<input_value> deadzone_modifier::apply(input_value value) const noexcept
{
    if (!valid())
    {
        return std::nullopt;
    }

    const auto length = std::hypot(static_cast<double>(value.x), value.y);
    if (!std::isfinite(length))
    {
        return std::nullopt;
    }

    if (length <= radius_)
    {
        return input_value{};
    }

    const auto scale = (std::min(1.0, length) - radius_) / (1 - radius_) / length;
    return checked(value.x * scale, value.y * scale);
}

/// @brief Analog values below unit length retain their strength.
std::optional<input_value> normalize_modifier::apply(input_value value) const noexcept
{
    const auto length = std::hypot(static_cast<double>(value.x), value.y);
    if (!std::isfinite(length))
    {
        return std::nullopt;
    }

    if (length <= 1)
    {
        return value;
    }

    return checked(value.x / length, value.y / length);
}

/// @brief Ordered immutable composition is bounded independently of event count.
modifier_chain::modifier_chain(std::vector<std::shared_ptr<const value_modifier>> modifiers)
    : modifiers_(std::move(modifiers))
{
}

/// @brief Validate the immutable parameters before admitting this policy.
bool modifier_chain::valid() const noexcept
{
    return modifiers_.size() <= 8 && std::all_of(modifiers_.begin(), modifiers_.end(),
                                                 [](const auto& p)
                                                 {
                                                     return p && p->valid();
                                                 });
}

/// @brief Custom processors execute on the owner and must honor the no-wait contract.
std::optional<input_value> modifier_chain::apply(input_value value) const noexcept
{
    if (!valid())
    {
        return std::nullopt;
    }

    for (const auto& modifier : modifiers_)
    {
        const auto next = modifier->apply(value);
        if (!next || !std::isfinite(next->x) || !std::isfinite(next->y))
        {
            return std::nullopt;
        }

        value = *next;
    }

    return value;
}

/// @brief Timing policies retain no mutable interaction state.
hold_trigger::hold_trigger(double seconds) : seconds_(seconds)
{
}

/// @brief Validate the immutable parameters before admitting this policy.
bool hold_trigger::valid() const noexcept
{
    return std::isfinite(seconds_) && seconds_ > 0;
}

/// @brief No worker, timer thread or sleep is needed for recognition.
trigger_decision hold_trigger::evaluate(trigger_sample sample) const noexcept
{
    if (!valid())
    {
        return trigger_decision::invalid;
    }

    return sample.elapsed >= seconds_ ? trigger_decision::perform
           : sample.released          ? trigger_decision::reject
                                      : trigger_decision::wait;
}

/// @brief Tap uses the same monotonic owner clock as hold.
tap_trigger::tap_trigger(double seconds) : seconds_(seconds)
{
}

/// @brief Validate the immutable parameters before admitting this policy.
bool tap_trigger::valid() const noexcept
{
    return std::isfinite(seconds_) && seconds_ > 0;
}

/// @brief Timely release performs; expiry rejects until neutral.
trigger_decision tap_trigger::evaluate(trigger_sample sample) const noexcept
{
    if (!valid())
    {
        return trigger_decision::invalid;
    }

    if (sample.elapsed > seconds_)
    {
        return trigger_decision::reject;
    }

    return sample.released ? trigger_decision::perform : trigger_decision::wait;
}
} // namespace atlas::input
