/** @file @brief Census of CPU projection, batching and fenced vertex uploads. */
#include "census.hpp"
#include "geometry.hpp"

namespace
{
using namespace atlas;
using namespace atlas::presentation;

/// @brief Solid quads need exactly one vertex scratch block and no binding sort.
class vertex_storage final : public ui_renderer::paint_scratch
{
  public:
    std::size_t bytes{}, calls{}, frees{}; ///< Last request and cumulative operation counts.
    bool refuse{};                         ///< Inject a failure before the first GPU mutation.

    void* allocate(std::size_t size) noexcept override
    {
        bytes = size;
        ++calls;
        return refuse ? nullptr : ::operator new(size, std::nothrow);
    } ///< Use the same replacement allocator as the remaining frame.

    void release(void* data) noexcept override
    {
        ++frees;
        ::operator delete(data);
    } ///< Count successful returns.
};

/// @brief Alternate scissor widths without changing the visible pixel or source vertices.
bool submit(offscreen& gpu, ui_renderer::paint_renderer& painter, vertex_storage& scratch,
            std::size_t count, bool split)
{
    auto quads = std::vector<ui::paint_quad>(count, square());
    if (split)
    {
        for (std::size_t i = 1; i < count; i += 2)
        {
            quads[i].clip.width = 8;
        }
    }

    const ui_renderer::paint_list list{viewport, quads};
    const auto before = gpu.resources.try_statistics();
    scratch.refuse = true;
    const auto refused = painter.submit_quads(list, gpu.target, {16, 16});
    scratch.refuse = false;
    const auto after = gpu.resources.try_statistics();
    if (!before.has_value() || !after.has_value() || !refused.error_if() ||
        *refused.error_if() != ui_renderer::paint_errc::scratch ||
        before.value_if()->upload_submissions != after.value_if()->upload_submissions ||
        before.value_if()->allocation_bytes != after.value_if()->allocation_bytes)
    {
        return false;
    }

    for (unsigned repeat = 0; repeat < 3; ++repeat)
    {
        const auto calls = scratch.calls;
        const auto frees = scratch.frees;
        census frame;
        const auto token = painter.submit_quads(list, gpu.target, {16, 16});
        const auto counts = frame.close();
        const auto draws = painter.last_draws();
        const auto bytes = painter.last_vertex_bytes();
        if (!token.has_value() || !draws.has_value() || !bytes.has_value() ||
            *draws.value_if() != (split ? count : 1) ||
            *bytes.value_if() != count * 6 * sizeof(renderer::vertex) ||
            scratch.bytes != *bytes.value_if() || scratch.calls != calls + 1 ||
            scratch.frees != frees + 1 || !gpu.drain())
        {
            return false;
        }

        const auto idle = gpu.resources.try_statistics();
        std::cout << count << ',' << *draws.value_if() << ',' << repeat << ',' << scratch.bytes
                  << ',' << counts.calls << ',' << counts.requested << ',' << counts.peak << ','
                  << counts.live << ',' << frame.elapsed << '\n';
        if (!within_budget("paint", counts.peak, count * 576 + *draws.value_if() * 384) ||
            !idle.has_value() || idle.value_if()->staging_bytes ||
            idle.value_if()->retired_resources ||
            idle.value_if()->allocation_bytes != before.value_if()->allocation_bytes ||
            !frame.balanced())
        {
            return false;
        }
    }

    return true;
}
} // namespace

/// @brief Reuse pipelines for the complete batching matrix.
int main()
{
    offscreen gpu;
    if (!gpu.initialize())
    {
        return 1;
    }

    auto scratch = std::make_shared<vertex_storage>();
    const auto paint = ui_renderer::paint_renderer::create(
        gpu.resources, gpu.passes, {}, {}, renderer::texture_format::rgba8_unorm, scratch);
    if (!paint.has_value())
    {
        return 1;
    }

    std::cout << "quads,draws,repeat,vertices,calls,requested,peak,submitted,us\n";
    for (const auto count : {64U, 1024U})
    {
        if (!submit(gpu, **paint.value_if(), *scratch, count, false) ||
            !submit(gpu, **paint.value_if(), *scratch, count, true))
        {
            return 1;
        }
    }

    return 0;
}
