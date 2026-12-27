/** @file @brief Upload immutable atlas pages and retire them through resource-store fences. */
#include <atlas/diagnostics/services.hpp>
#include <atlas/ui_text/paint.hpp>
#include <limits>
#include <new>

namespace atlas::ui_text
{
/// @brief Enqueue each bounded page upload and retain its descriptor for ordered submissions.
renderer::resource_result<std::unique_ptr<uploaded_atlas>>
uploaded_atlas::create(renderer::resource_store& resources, const glyph_atlas& atlas,
                       std::uint64_t first_texture_key, const diagnostics::services& sinks) noexcept
{
    /// @brief A complete upload or admission failure.
    using upload = renderer::resource_result<std::unique_ptr<uploaded_atlas>>;
    diagnostics::operation_measurement scope{sinks, {"ui.text.upload", "ui.text.cpu"}};
    const auto pages = atlas.pages();
    if (!first_texture_key ||
        (!pages.empty() &&
         pages.size() - 1 > std::numeric_limits<std::uint64_t>::max() - first_texture_key))
    {
        scope.fail();
        return upload::failure(renderer::resource_errc::invalid_description);
    }

    std::unique_ptr<uploaded_atlas> candidate{new (std::nothrow) uploaded_atlas{resources}};
    if (!candidate)
    {
        scope.fail();
        return upload::failure(renderer::resource_errc::capacity_exceeded);
    }

    candidate->textures_.reserve(pages.size());
    candidate->bindings_.reserve(pages.size());
    for (const auto& page : pages)
    {
        const auto texture = resources.try_create_texture({atlas.side(), atlas.side()});
        if (const auto* error = texture.error_if())
        {
            scope.fail();
            return upload::failure(*error);
        }

        const auto handle = *texture.value_if();
        candidate->textures_.push_back(handle);
        const auto staged = resources.try_upload(handle, page.rgba);
        if (const auto* error = staged.error_if())
        {
            scope.fail();
            return upload::failure(*error);
        }

        const auto view = resources.try_create_view(handle);
        if (const auto* error = view.error_if())
        {
            scope.fail();
            return upload::failure(*error);
        }

        candidate->bindings_.push_back(
            {first_texture_key + candidate->bindings_.size(), *view.value_if()});
    }

    return upload::success(std::move(candidate));
}

/// @brief Release views before their underlying pages, including partially admitted candidates.
uploaded_atlas::~uploaded_atlas()
{
    for (const auto& binding : bindings_)
    {
        (void)resources_.try_release(binding.view);
    }

    for (const auto texture : textures_)
    {
        (void)resources_.try_release(texture);
    }
}

/// @brief Poll initialized pages on the graphics coordinator.
renderer::resource_result<bool> uploaded_atlas::ready() const noexcept
{
    for (const auto texture : textures_)
    {
        auto state = resources_.try_ready(texture);
        if (!state.has_value() || !*state.value_if())
        {
            return state;
        }
    }

    return renderer::resource_result<bool>::success(true);
}

/// @brief Publication is atomic across pages so callers can retain the previous atlas until ready.
renderer::resource_result<std::span<const ui_renderer::texture_binding>>
uploaded_atlas::bindings() const noexcept
{
    /// @brief Readable views or a registry error.
    using published = renderer::resource_result<std::span<const ui_renderer::texture_binding>>;
    const auto state = ready();
    if (const auto* error = state.error_if())
    {
        return published::failure(*error);
    }

    if (!*state.value_if())
    {
        return published::failure(renderer::resource_errc::uninitialized);
    }

    return published::success(std::span{bindings_});
}
} // namespace atlas::ui_text
