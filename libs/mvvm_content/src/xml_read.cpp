/** @file @brief Deserialize editable definitions from bounded streamer-provided UTF-8 buffers. */
#include "content_state.hpp"
#include <stdexcept>

namespace atlas::mvvm_content
{
namespace
{
/// @brief Preserve the existing schema and collection failure categories.
[[noreturn]] void reject_limit(const content_error& parsed)
{
    if (parsed.code == content_errc::collection_limit)
    {
        throw std::overflow_error("MVVM XML collection limit exhausted");
    }

    detail::reject_definition(parsed);
}
} // namespace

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

/// @brief Compatibility entry point for existing editor and UI loaders.
mvvm::definition parse_xml(std::string_view bytes, content_limits limits,
                           const diagnostics::services& destinations)
{
    auto result = try_parse_xml(bytes, limits, destinations);
    if (auto* source = result.value_if())
    {
        return std::move(*source);
    }

    const auto& parsed = *result.error_if();
    if (parsed.code == content_errc::xml_syntax || parsed.code == content_errc::vocabulary)
    {
        throw std::invalid_argument("invalid MVVM XML at byte " + std::to_string(parsed.offset) +
                                    ": " + parsed.message);
    }

    reject_limit(parsed);
}
} // namespace atlas::mvvm_content
