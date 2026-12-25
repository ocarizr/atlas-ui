/** @file @brief Shared bounded content validation and strict XML vocabulary helpers. */
#pragma once
#include <atlas/mvvm_content/document.hpp>
#include <pugixml.hpp>

namespace atlas::mvvm_content::detail
{
using rejection = std::optional<content_error>;              ///< No error on successful processing.
[[nodiscard]] rejection check_limits(content_limits limits); ///< Validate processing budgets.
[[nodiscard]] rejection check_definition(const mvvm::definition& source,
                                         content_limits limits); ///< Bound before copying metadata.
[[noreturn]] void
reject_definition(const content_error& error); ///< Map legacy schema and budget failures.
[[nodiscard]] bool write_collections(pugi::xml_node root,
                                     const mvvm::definition& source); ///< Canonical collections.
std::string_view type_name(mvvm::value_type type); ///< Validated XML/C++ scalar spelling.
[[nodiscard]] bool write_scalar(pugi::xml_node node,
                                const mvvm::value& data); ///< Write the canonical type and default.
[[nodiscard]] bool
write_fields(pugi::xml_node fields,
             const std::vector<mvvm::field_definition>& source); ///< Named scalar fields.

/// @brief Preserve the first XML rejection and discard the candidate before publication.
class xml_reader
{
  public:
    explicit xml_reader(content_limits bounds) : limits(bounds)
    {
    } ///< One bounded document.

    parsed_definition read(std::string_view bytes); ///< Validate before returning the candidate.

  private:
    content_limits limits;                                 ///< Budgets for this operation.
    rejection error;                                       ///< First syntax or vocabulary error.
    void reject(pugi::xml_node node, const char* message); ///< Record one grammar violation.
    bool room(std::size_t size, std::size_t maximum);      ///< Check before growing a sequence.
    void read_groups(pugi::xml_node root, mvvm::definition& result); ///< Read each namespace once.
    void read_collections(pugi::xml_node group,
                          mvvm::definition& result); ///< Strict collection XML.
    void read_fields(pugi::xml_node group,
                     std::vector<mvvm::field_definition>& fields); ///< Shared scalar field grammar.
    void read_items(pugi::xml_node group,
                    mvvm::collection_definition& collection); ///< Ordered records.
    void read_signals(pugi::xml_node parent, const char* tag,
                      std::vector<mvvm::signal_definition>& result); ///< Typed signatures.
    mvvm::value_type parse_type(pugi::xml_node node);                ///< Reject unknown types.
    mvvm::value parse_value(pugi::xml_node node); ///< Strict locale-independent conversion.
    void attributes(pugi::xml_node node, std::initializer_list<std::string_view>
                                             allowed); ///< Reject duplicate or unknown attributes.
    std::string required(pugi::xml_node node,
                         const char* name); ///< Required even for empty values.
    void empty(pugi::xml_node node);        ///< Require leaf.
    std::vector<pugi::xml_node>
    children(pugi::xml_node node); ///< Ignore only comments and whitespace.
};
} // namespace atlas::mvvm_content::detail
