/** @file @brief Parse the editor query language with bounded RE2 evaluation. */
#include "content_query.hpp"
#include <algorithm>
#include <memory>
#include <re2/re2.h>

namespace atlas::editor
{
namespace
{
constexpr std::string_view whitespace = " \t\r\n"; ///< Separators between query terms.

/// @brief Translate glob wildcards while keeping every other character literal.
std::string glob_regex(std::string_view glob)
{
    std::string pattern = "^";
    while (!glob.empty())
    {
        const auto next = glob.find_first_of("*?");
        pattern += RE2::QuoteMeta(glob.substr(0, next));
        if (next == std::string_view::npos)
        {
            break;
        }

        pattern += glob[next] == '*' ? ".*" : ".";
        glob.remove_prefix(next + 1);
    }

    return pattern + '$';
}

/// @brief Read one optional quoted value without consuming regex escapes.
std::string read_value(std::string_view& query, std::string& error)
{
    if (!query.starts_with('"'))
    {
        const auto end = std::min(query.find_first_of(whitespace), query.size());
        std::string value{query.substr(0, end)};
        query.remove_prefix(end);
        return value;
    }

    query.remove_prefix(1);
    std::string value;
    while (!query.empty() && query.front() != '"')
    {
        if (query.starts_with("\\\""))
        {
            query.remove_prefix(1);
        }

        value += query.front();
        query.remove_prefix(1);
    }

    if (query.empty())
    {
        error = "Unclosed quoted search value";
        return {};
    }

    query.remove_prefix(1);
    if (!query.empty() && whitespace.find(query.front()) == std::string_view::npos)
    {
        error = "Separate search terms with a space";
    }

    return value;
}

/// @brief Compile a single partial-name, glob, or regex predicate.
void append_name_filter(content_query& output, std::string_view field, const std::string& value)
{
    if (field == "name")
    {
        output.predicates.emplace_back(
            [needle = fold_content_name(value)](std::string_view name)
            {
                return fold_content_name(name).find(needle) != std::string::npos;
            });
        return;
    }

    if (field != "name-glob" && field != "name-regex")
    {
        output.error = "Unknown search field: " + std::string{field};
        return;
    }

    RE2::Options options;
    options.set_case_sensitive(false);
    options.set_log_errors(false);
    options.set_max_mem(256LL * 1024);
    auto regex = std::make_shared<RE2>(field == "name-glob" ? glob_regex(value) : value, options);
    if (!regex->ok())
    {
        output.error = "Invalid search pattern: " + regex->error();
        return;
    }

    output.predicates.emplace_back(
        [regex = std::move(regex)](std::string_view name)
        {
            return RE2::PartialMatch(name, *regex);
        });
}

/// @brief Incomplete type names are ordinary while an author is entering a query.
void append_type_filter(content_query& output, std::string_view value)
{
    const auto name = fold_content_name(value);
    for (std::size_t index = 0; index < output.types.size(); ++index)
    {
        if (assets::format_type(static_cast<assets::asset_type>(index)) == name)
        {
            output.types.set(index);
            return;
        }
    }

    output.error = "Unknown asset type: " + name;
}
} // namespace

/// @brief Fold the portable ASCII filename alphabet without locale rules.
std::string fold_content_name(std::string_view name)
{
    std::string result{name};
    std::ranges::transform(result, result.begin(),
                           [](char c)
                           {
                               return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
                           });
    return result;
}

/// @brief Match a scope at a complete folder component boundary.
bool content_in_folder(std::string_view path, std::string_view folder)
{
    return folder.empty() ||
           (path.size() > folder.size() && path[folder.size()] == '/' &&
            fold_content_name(path.substr(0, folder.size())) == fold_content_name(folder));
}

/// @brief Apply the name predicates and selected types for a valid query.
bool content_query::matches(assets::asset_type type, std::string_view name) const
{
    return error.empty() && (types.none() || types.test(static_cast<std::size_t>(type))) &&
           std::ranges::all_of(predicates,
                               [name](const auto& predicate)
                               {
                                   return predicate(name);
                               });
}

namespace
{
/// @brief Serialize the name terms and canonical type selection.
std::string format_query(std::string result, const content_types& selection)
{
    for (std::size_t index = 0; index < selection.size(); ++index)
    {
        if (selection.test(index))
        {
            if (!result.empty())
            {
                result += ' ';
            }

            result += "type:";
            result += assets::format_type(static_cast<assets::asset_type>(index));
        }
    }

    return result;
}
} // namespace

/// @brief Apply a single checkbox toggle to the query text.
std::string content_query::with_type_toggled(assets::asset_type type) const
{
    auto selection = types;
    selection.flip(static_cast<std::size_t>(type));
    return format_query(names, selection);
}

/// @brief Clear name terms while retaining type selection.
std::string content_query::without_names() const
{
    return format_query({}, types);
}

/// @brief Parse search terms and retain diagnostics for incomplete input.
content_query parse_content_query(std::string_view query)
{
    content_query output;
    if (query.size() > 512)
    {
        output.error = "Search is limited to 512 UTF-8 bytes";
        return output;
    }

    while (output.error.empty())
    {
        query.remove_prefix(std::min(query.find_first_not_of(whitespace), query.size()));
        if (query.empty())
        {
            return output;
        }

        const auto start = query;
        auto field = std::string_view{"name"};
        const auto separator = query.find_first_of(" \t\r\n:\"");
        if (separator != std::string_view::npos && query[separator] == ':')
        {
            field = query.substr(0, separator);
            query.remove_prefix(separator + 1);
        }

        const auto value = read_value(query, output.error);
        if (!output.error.empty())
        {
            break;
        }

        if (value.empty())
        {
            output.error = "Search terms require a value";
            break;
        }

        if (field == "type")
        {
            append_type_filter(output, value);
            continue;
        }

        append_name_filter(output, field, value);
        if (!output.names.empty())
        {
            output.names += ' ';
        }

        output.names += start.substr(0, start.size() - query.size());
    }

    return output;
}
} // namespace atlas::editor
