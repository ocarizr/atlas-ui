/** @file @brief Serial command admission implementation. */
#include "command_state.hpp"
#include "preparation_limit.hpp"
#include <atlas/ui/material.hpp>
#include <cmath>

namespace atlas::ui
{
namespace
{
/// @brief Reject invalid keys, types and values before changing reserved producer storage.
bool validate(element_handle target, property field, const property_value& value,
              std::uint64_t producer)
{
    if (target.generation == 0 || producer == 0)
    {
        return false;
    }

    if (field == property::text)
    {
        const auto* text = std::get_if<std::shared_ptr<const std::string>>(&value);
        if (!text || !*text || (*text)->size() > 4096)
        {
            return false;
        }

        return true;
    }

    if (field == property::visible)
    {
        if (!std::holds_alternative<bool>(value))
        {
            return false;
        }

        return true;
    }

    if ((field == property::width || field == property::height) &&
        std::holds_alternative<std::monostate>(value))
    {
        return true;
    }

    const auto* scalar = std::get_if<float>(&value);
    if (!scalar || !valid_scalar(field, *scalar))
    {
        return false;
    }

    return true;
}
} // namespace

/// @brief Shared numeric domain for commands and track keys.
bool valid_scalar(property field, float value) noexcept
{
    if (paint_color_slot(field))
    {
        return value >= 0 && value <= 1;
    }

    if (field == property::scroll_x || field == property::scroll_y)
    {
        return std::isfinite(value);
    }

    if (material_slot(field))
    {
        return valid_material_slot(material_kind::texture, field, value) ||
               valid_material_slot(material_kind::shape, field, value);
    }

    if (field == property::visible || field > property::canvas_y_anchor_max ||
        !std::isfinite(value))
    {
        return false;
    }

    if ((field >= property::translate_x && field <= property::translate_y) ||
        field == property::rotate ||
        (field >= property::canvas_x_offset_min && field <= property::canvas_y_offset_max))
    {
        return true;
    }

    return value >= 0 &&
           ((field != property::opacity && field < property::canvas_x_anchor_min) || value <= 1);
}

/// @brief Index the closed command vocabulary without exposing its storage.
std::string_view property_name(property field) noexcept
{
    if (paint_color_slot(field))
    {
        constexpr std::array<std::string_view, 4> names{"paint-red", "paint-green", "paint-blue",
                                                        "paint-alpha"};
        return names[static_cast<unsigned>(field) - static_cast<unsigned>(property::paint_red)];
    }

    if (field == property::text)
    {
        return "text";
    }

    if (field == property::scroll_x || field == property::scroll_y)
    {
        return field == property::scroll_x ? "scroll-x" : "scroll-y";
    }

    if (material_slot(field))
    {
        return material_slot_name(field);
    }

    constexpr std::array<std::string_view, 26> names{"width",
                                                     "height",
                                                     "opacity",
                                                     "visible",
                                                     "translate-x",
                                                     "translate-y",
                                                     "scale-x",
                                                     "scale-y",
                                                     "rotate",
                                                     "margin-left",
                                                     "margin-top",
                                                     "margin-right",
                                                     "margin-bottom",
                                                     "padding-left",
                                                     "padding-top",
                                                     "padding-right",
                                                     "padding-bottom",
                                                     "spacing",
                                                     "canvas-x-offset-min",
                                                     "canvas-x-offset-max",
                                                     "canvas-y-offset-min",
                                                     "canvas-y-offset-max",
                                                     "canvas-x-anchor-min",
                                                     "canvas-x-anchor-max",
                                                     "canvas-y-anchor-min",
                                                     "canvas-y-anchor-max"};
    const auto index = static_cast<std::size_t>(field);
    static_assert(names.size() == static_cast<std::size_t>(property::canvas_y_anchor_max) + 1);
    return index < names.size() ? names[index] : "unknown";
}

/// @brief Null means the standard allocation resource; applications may inject their shared PMR.
command_buffer::command_buffer(command_limits limits,
                               std::shared_ptr<std::pmr::memory_resource> memory,
                               diagnostics::services destinations)
{
    if (limits.max_commands == 0 || limits.max_commands > 65536 || limits.max_batches == 0 ||
        limits.max_batches > 1024 || limits.max_warning_details > 64)
    {
        initialization_ = {frame_errc::invalid_request};
        return;
    }

    if (!memory)
    {
        memory = std::shared_ptr<std::pmr::memory_resource>(std::pmr::new_delete_resource(),
                                                            [](std::pmr::memory_resource*)
                                                            {
                                                            });
    }

    if (!detail::preparation_limit::admit(memory.get()))
    {
        initialization_ = {frame_errc::storage_exhausted};
        return;
    }

    impl_ = std::make_unique<impl>(limits, std::move(memory), std::move(destinations));
}

/// @brief Bind the tree-owned producer to its session and borrowed reentrancy guard.
command_buffer::command_buffer(std::uint64_t session, const bool* tree_busy, command_limits limits,
                               std::shared_ptr<std::pmr::memory_resource> memory,
                               diagnostics::services destinations)
    : command_buffer(limits, std::move(memory), std::move(destinations))
{
    if (!impl_)
    {
        return;
    }

    impl_->session = session;
    impl_->tree_busy = tree_busy;
}

/// @brief Published batches may outlive this owner; producer destruction remains owner-affine.
command_buffer::~command_buffer() = default;

/// @brief Reject foreign access before examining any mutable state.
frame_status command_buffer::check(bool need_frame) const noexcept
{
    if (!impl_)
    {
        return initialization_;
    }

    if (impl_->owner != std::this_thread::get_id())
    {
        return {frame_errc::wrong_thread};
    }

    if (impl_->sealing || (impl_->tree_busy && *impl_->tree_busy) || (need_frame && !impl_->frame))
    {
        return {frame_errc::invalid_state};
    }

    return {};
}

/// @brief New frames cannot silently discard pending dispatch work or reuse earlier identities.
frame_status command_buffer::begin_frame(std::uint64_t frame)
{
    if (const auto status = check(false); !status)
    {
        return status;
    }

    if (frame == 0 || frame <= impl_->frame)
    {
        return {frame_errc::invalid_request};
    }

    if (impl_->sealed != impl_->history.size())
    {
        return {frame_errc::invalid_state};
    }

    impl_->history.clear();
    impl_->sealed = 0;
    impl_->ordinal = 0;
    impl_->frame = frame;
    return {};
}

/// @brief Append is allocation-free after construction; serial order is the authoritative order.
frame_status command_buffer::set(element_handle target, property field, property_value value,
                                 std::uint64_t producer)
{
    if (const auto status = check(); !status)
    {
        return status;
    }

    if (!validate(target, field, value, producer))
    {
        return {frame_errc::invalid_request};
    }

    if (impl_->session != 0 && target.session != impl_->session)
    {
        return {frame_errc::invalid_request};
    }

    if (impl_->capacity_for(1) != command_capacity::available)
    {
        return {frame_errc::capacity_exceeded};
    }

    impl_->history.push_back(
        {target, field, std::move(value), producer, impl_->history.size() + 1});
    return {};
}

/// @brief Allow a producer to defer an entire group without consuming command history.
command_capacity command_buffer::capacity_for(std::size_t writes) const
{
    return check() ? impl_->capacity_for(writes) : command_capacity::unavailable;
}

/// @brief Check the remaining frame budget without changing pending or sealed history.
frame_status command_buffer::require_capacity(std::size_t writes) const
{
    if (const auto status = check(); !status)
    {
        return status;
    }

    return impl_->capacity_for(writes) == command_capacity::available
               ? frame_status{}
               : frame_status{frame_errc::capacity_exceeded};
}

/// @brief Roll back an unsealed dispatch; keep earlier conflict history intact.
frame_status command_buffer::discard_pending()
{
    if (const auto status = check(); !status)
    {
        return status;
    }

    impl_->history.resize(impl_->sealed);
    return {};
}

/// @brief Producer observations obey the same ownership and reentrancy policy as admission.
std::size_t command_buffer::pending() const
{
    return try_pending().value_or(0);
}

/// @brief Distinguish an unavailable producer from an empty pending range.
std::optional<std::size_t> command_buffer::try_pending() const noexcept
{
    if (!check())
    {
        return std::nullopt;
    }

    return impl_->history.size() - impl_->sealed;
}
} // namespace atlas::ui
