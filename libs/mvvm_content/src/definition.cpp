/** @file @brief Bound definition data before constructing schema metadata. */
#include "content_state.hpp"

namespace atlas::mvvm_content::detail
{
/// @brief Validate XML and generator limits before processing.
rejection check_limits(content_limits limits)
{
    if (!limits.max_bytes || limits.max_bytes > 16777216)
    {
        return content_error{content_errc::limits, "invalid MVVM content byte limit"};
    }

    return std::nullopt;
}

/// @brief Count large text/name data before schema compilation copies it.
rejection check_definition(const mvvm::definition& source, content_limits limits)
{
    if (auto error = check_limits(limits))
    {
        return error;
    }

    std::size_t used = 0;
    const auto account = [&](std::string_view text)
    {
        if (used > limits.max_bytes || text.size() > limits.max_bytes - used)
        {
            used = limits.max_bytes + 1;
            return;
        }

        used += text.size();
    };
    account(source.name);
    for (const auto& field : source.fields)
    {
        account(field.name);
        if (const auto* text = std::get_if<std::string>(&field.initial))
        {
            account(*text);
        }
    }

    for (const auto& collection : source.collections)
    {
        account(collection.name);
        for (const auto& field : collection.fields)
        {
            account(field.name);
            if (const auto* text = std::get_if<std::string>(&field.initial))
            {
                account(*text);
            }
        }

        for (const auto& item : collection.items)
        {
            for (const auto& field : item.fields)
            {
                if (const auto* text = std::get_if<std::string>(&field))
                {
                    account(*text);
                }
            }
        }
    }

    for (const auto* signals : {&source.actions, &source.events})
    {
        for (const auto& signal : *signals)
        {
            account(signal.name);
            for (const auto& parameter : signal.parameters)
            {
                account(parameter.name);
            }
        }
    }

    if (used > limits.max_bytes)
    {
        return content_error{content_errc::definition_limit, "MVVM content byte limit exhausted"};
    }

    const auto compiled = mvvm::try_compile(source, limits.schema);
    if (const auto* failure = compiled.error_if())
    {
        return content_error{content_errc::schema, failure->message, 0, *failure};
    }

    return std::nullopt;
}

} // namespace atlas::mvvm_content::detail
