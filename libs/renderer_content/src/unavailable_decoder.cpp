/** @file @brief SDK-free decoder selection reports explicit native unavailability. */
#include <atlas/renderer_content/images.hpp>

namespace atlas::renderer_content
{
/// @brief Portable consumers can inject a buffer decoder without acquiring Windows SDK types.
std::shared_ptr<const image_decoder> make_image_decoder()
{
    return {};
}
} // namespace atlas::renderer_content
