/** @file @brief Canonical editor serialization without filesystem ownership. */
#include "content_state.hpp"
#include "xml_writer.hpp"

namespace atlas::mvvm_content
{
namespace
{
/// @brief Preserve declared parameter order in both XML and generated factories.
bool write_signals(pugi::xml_node parent, const char* tag,
                   const std::vector<mvvm::signal_definition>& signals)
{
    if (!parent)
    {
        return false;
    }

    for (const auto& signal : signals)
    {
        auto node = parent.append_child(tag);
        if (!node.append_attribute("name").set_value(signal.name.c_str()))
        {
            return false;
        }

        for (const auto& parameter : signal.parameters)
        {
            auto child = node.append_child("Param");
            const auto type = detail::type_name(parameter.type);
            if (!child.append_attribute("name").set_value(parameter.name.c_str()) ||
                !child.append_attribute("type").set_value(type.data(), type.size()))
            {
                return false;
            }
        }
    }

    return true;
}
} // namespace

/// @brief XML is an authoring contract, never an ABI dump of runtime objects.
generated_source try_write_xml(const mvvm::definition& source, content_limits limits,
                               const diagnostics::services& destinations)
{
    diagnostics::operation_measurement scope{destinations, {"mvvm.xml.write", "mvvm.content"}};
    if (auto error = detail::check_definition(source, limits))
    {
        scope.fail();
        return generated_source::failure(*error);
    }

    pugi::xml_document document;
    auto declaration = document.append_child(pugi::node_declaration);
    auto root = document.append_child("ViewModel");
    if (!declaration.append_attribute("version").set_value("1.0") ||
        !declaration.append_attribute("encoding").set_value("UTF-8") ||
        !root.append_attribute("version").set_value("1") ||
        !root.append_attribute("name").set_value(source.name.c_str()) ||
        !detail::write_fields(root.append_child("Fields"), source.fields) ||
        !detail::write_collections(root, source) ||
        !write_signals(root.append_child("Actions"), "Action", source.actions) ||
        !write_signals(root.append_child("Events"), "Event", source.events))
    {
        scope.fail();
        return generated_source::failure(
            content_error{content_errc::serialization, "MVVM XML serialization failed"});
    }

    detail::xml_writer output{limits.max_bytes};
    document.save(output, "  ", pugi::format_default, pugi::encoding_utf8);
    if (output.exhausted)
    {
        scope.fail();
        return generated_source::failure(
            content_error{content_errc::output_limit, "MVVM XML output limit exhausted"});
    }

    return generated_source::success(std::move(output.text));
}
} // namespace atlas::mvvm_content
