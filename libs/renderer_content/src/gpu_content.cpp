/** @file @brief Fenced texture ownership and exact-description pipeline reuse. */
#include <algorithm>
#include <atlas/diagnostics/services.hpp>
#include <atlas/renderer_content/gpu_content.hpp>

namespace atlas::renderer_content
{
namespace
{
/// @brief Report checked GPU failures in the same diagnostic measurement as successful work.
template <class T>
renderer::resource_result<T> reject(diagnostics::operation_measurement& scope,
                                    renderer::resource_errc error)
{
    scope.fail();
    return renderer::resource_result<T>::failure(error);
}
} // namespace

/// @brief Keep the owner alive throughout admission so all partial resources are retired.
texture_upload::texture_upload(renderer::resource_store& resources,
                               std::shared_ptr<const image_data> image,
                               diagnostics::services destinations)
    : resources_(resources), image_(std::move(image)), destinations_(std::move(destinations))
{
}

/// @brief Validate before allocation and publish only a complete texture and view pair.
renderer::resource_result<std::unique_ptr<texture_upload>>
texture_upload::create(renderer::resource_store& resources,
                       const std::shared_ptr<const image_data>& image,
                       const diagnostics::services& destinations, renderer::texture_format format)
{
    using owner = std::unique_ptr<texture_upload>; ///< One owner for each admitted pair.
    diagnostics::operation_measurement scope{destinations,
                                             {"content.texture.upload", "content.cpu"}};
    if (!image || !image->try_validate().has_value() ||
        (format != renderer::texture_format::rgba8_unorm &&
         format != renderer::texture_format::rgba8_srgb))
    {
        return reject<owner>(scope, renderer::resource_errc::invalid_description);
    }

    owner pending{new (std::nothrow) texture_upload{resources, image, destinations}};
    if (!pending)
    {
        return reject<owner>(scope, renderer::resource_errc::allocation_budget);
    }

    const auto texture = resources.try_create_texture(
        {image->width, image->height, renderer::texture_role::sampled, format});
    if (const auto* error = texture.error_if())
    {
        return reject<owner>(scope, *error);
    }

    pending->binding_.texture = *texture.value_if();
    const auto upload = resources.try_upload(pending->binding_.texture, image->pixels);
    if (const auto* error = upload.error_if())
    {
        return reject<owner>(scope, *error);
    }

    pending->completion_ = *upload.value_if();
    const auto view = resources.try_create_view(pending->binding_.texture);
    if (const auto* error = view.error_if())
    {
        return reject<owner>(scope, *error);
    }

    pending->binding_.view = *view.value_if();
    return renderer::resource_result<owner>::success(std::move(pending));
}

/// @brief Release handles on rollback and on normal retirement.
texture_upload::~texture_upload()
{
    if (binding_.texture.owner != 0 && !cancel().has_value())
    {
        diagnostics::write(destinations_, diagnostics::log_level::warning, "renderer.content",
                           "Texture retirement failed");
    }
}

/// @brief Poll actual GPU initialization before releasing retained decoded CPU pixels.
bool texture_upload::ready()
{
    if (binding_.texture.owner == 0)
    {
        return false;
    }

    if (!resources_.try_collect(completion_).has_value())
    {
        return false;
    }

    image_.reset();
    return true;
}

/// @brief A completed CPU request alone never exposes a usable native texture.
renderer::resource_result<texture_binding> texture_upload::binding()
{
    if (!ready())
    {
        return renderer::resource_result<texture_binding>::failure(
            binding_.texture.owner == 0 ? renderer::resource_errc::cancelled
                                        : renderer::resource_errc::uninitialized);
    }

    return renderer::resource_result<texture_binding>::success(binding_);
}

/// @brief Staging is independently retained by resource_store through the transfer fence.
renderer::resource_result<void> texture_upload::cancel()
{
    diagnostics::operation_measurement scope{destinations_,
                                             {"content.texture.retire", "content.cpu"}};
    if (binding_.view.owner != 0)
    {
        auto retired = resources_.try_release(binding_.view);
        if (!retired.has_value())
        {
            scope.fail();
            return retired;
        }

        binding_.view = {};
    }

    if (binding_.texture.owner != 0)
    {
        auto retired = resources_.try_release(binding_.texture);
        if (!retired.has_value())
        {
            scope.fail();
            return retired;
        }

        binding_.texture = {};
    }

    image_.reset();
    return renderer::resource_result<void>::success();
}

/// @brief Reserve cache entries before publishing pipelines so insertion cannot lose a handle.
pipeline_cache::pipeline_cache(renderer::pass_renderer& renderer, std::size_t capacity,
                               diagnostics::services destinations)
    : renderer_(renderer), capacity_(capacity), destinations_(std::move(destinations))
{
    if (capacity > 0 && capacity <= 4096)
    {
        entries_.reserve(capacity);
    }
}

/// @brief Release native pipeline ownership through the registry's last-use fences.
pipeline_cache::~pipeline_cache()
{
    if (!entries_.empty() && !clear().has_value())
    {
        diagnostics::write(destinations_, diagnostics::log_level::warning, "renderer.content",
                           "Pipeline retirement failed");
    }
}

/// @brief Exact comparisons avoid source-hash collisions and cache no failed compilation.
renderer::resource_result<renderer::pipeline_handle>
pipeline_cache::get(const renderer::pipeline_description& description)
{
    using response =
        renderer::resource_result<renderer::pipeline_handle>; ///< Cached or newly compiled handle.
    diagnostics::operation_measurement scope{destinations_,
                                             {"content.pipeline.get", "content.cpu"}};
    const auto access = renderer_.try_access();
    if (const auto* error = access.error_if())
    {
        return reject<renderer::pipeline_handle>(scope, *error);
    }

    if (capacity_ == 0 || capacity_ > 4096)
    {
        return reject<renderer::pipeline_handle>(scope,
                                                 renderer::resource_errc::invalid_description);
    }

    const auto found = std::find_if(entries_.begin(), entries_.end(),
                                    [&](const auto& value)
                                    {
                                        return value.description == description;
                                    });
    if (found != entries_.end())
    {
        return response::success(found->pipeline);
    }

    if (entries_.size() == capacity_)
    {
        return reject<renderer::pipeline_handle>(scope, renderer::resource_errc::capacity_exceeded);
    }

    entry pending{description, {}};
    auto compiled = renderer_.try_create_pipeline(description);
    if (!compiled.has_value())
    {
        scope.fail();
        return compiled;
    }

    pending.pipeline = *compiled.value_if();
    entries_.push_back(std::move(pending));
    return compiled;
}

/// @brief Clearing invalidates borrowed handles; existing native submissions remain protected.
renderer::resource_result<void> pipeline_cache::clear()
{
    diagnostics::operation_measurement scope{destinations_,
                                             {"content.pipeline.clear", "content.cpu"}};
    auto access = renderer_.try_access();
    if (!access.has_value())
    {
        scope.fail();
        return access;
    }

    while (!entries_.empty())
    {
        auto retired = renderer_.try_release(entries_.back().pipeline);
        if (!retired.has_value())
        {
            scope.fail();
            return retired;
        }

        entries_.pop_back();
    }

    return renderer::resource_result<void>::success();
}

/// @brief Observe the number of cached exact descriptions on the owning coordinator.
std::optional<std::size_t> pipeline_cache::size() const
{
    if (!renderer_.try_access().has_value())
    {
        return {};
    }

    return entries_.size();
}
} // namespace atlas::renderer_content
