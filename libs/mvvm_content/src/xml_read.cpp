/** @file @brief Deserialize editable definitions from bounded streamer-provided UTF-8 buffers. */
#include "content_state.hpp"

namespace atlas::mvvm_content
{
/// @brief Report explicit failures once even when diagnostics are enabled.
parsed_definition try_parse_xml(std::string_view bytes, content_limits limits,
                                const diagnostics::services& destinations)
{
    diagnostics::operation_measurement scope{destinations, {"mvvm.xml.read", "mvvm.content"}};
    auto parsed = detail::xml_reader{limits}.read(bytes);
    if (!parsed.has_value())
    {
        scope.fail();
    }

    return parsed;
}
} // namespace atlas::mvvm_content
