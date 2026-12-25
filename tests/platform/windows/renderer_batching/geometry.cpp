/** @file @brief Equivalent six-vertex, four-vertex indexed and rectangle instance payloads. */
#include "study.hpp"

namespace atlas::renderer::benchmarks
{
/// @brief Preserve the triangle sequence while changing only the geometry representation.
study_result<geometry> prepare(strategy mode, UINT count)
{
    if (count == 0 || count > 4096)
    {
        return study_result<geometry>::failure(study_errc::invalid_geometry);
    }

    geometry result;
    constexpr std::array<std::array<float, 2>, 4> corners{{{0, 0}, {1, 0}, {0, 1}, {1, 1}}};
    constexpr std::array<UINT, 6> order{0, 1, 2, 2, 1, 3};
    const UINT stride = mode == strategy::instanced ? 1U : mode == strategy::indexed ? 4U : 6U;
    result.vertices.reserve(static_cast<std::size_t>(count) * stride);
    if (mode == strategy::indexed)
    {
        result.indices.reserve(static_cast<std::size_t>(count) * 6);
    }

    for (UINT index = 0; index < count; ++index)
    {
        const auto cell = index / 4;
        const auto row = cell / 32;
        const auto layer = index % 4;
        const float x = static_cast<float>((cell % 32) * 32 + layer * 2) / 512 - 1;
        const float y = 1 - static_cast<float>(row * 32 + layer * 2) / 512;
        const float z = layer % 2 == 0 ? 0.25F : 0.75F;
        const std::array<float, 4> color{static_cast<float>(layer + 1) / 4,
                                         static_cast<float>(4 - layer) / 4, 0.5F, 0.5F};
        if (mode == strategy::instanced)
        {
            result.vertices.push_back({{x, y, z}, color, {24.0F / 512, -24.0F / 512}});
            continue;
        }

        for (UINT corner = 0; corner < stride; ++corner)
        {
            const auto uv = corners[mode == strategy::indexed ? corner : order[corner]];
            result.vertices.push_back(
                {{x + uv[0] * 24.0F / 512, y - uv[1] * 24.0F / 512, z}, color, uv});
        }

        if (mode == strategy::indexed)
        {
            for (const auto corner : order)
            {
                result.indices.push_back(index * 4 + corner);
            }
        }
    }

    return study_result<geometry>::success(std::move(result));
}
} // namespace atlas::renderer::benchmarks
