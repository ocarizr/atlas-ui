/** @file @brief Acquire authored UI, model and Lua bytes through the typed streamer. */
#include "storage.hpp"
#include "document_validation.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>
#include <atlas/jobs/execution.hpp>

namespace atlas::ui_content::detail
{
/// @brief The owner waits only during explicit composition; worker delivery only moves bytes.
std::optional<std::string> acquire(assets::asset_info asset, std::size_t maximum,
                                   const construction& options)
{
    diagnostics::operation_measurement scope{options.diagnostics,
                                             {"ui.content.acquire", "ui.content"}};
    if ((!options.staged && !jobs::is_coordinator_thread()) || !asset.byte_size ||
        asset.byte_size > maximum)
    {
        scope.fail();
        return {};
    }

    if (options.reads.cancellation.stop_requested())
    {
        scope.fail();
        return {};
    }

    if (options.staged)
    {
        const auto found =
            std::ranges::find_if(*options.staged,
                                 [&](const auto& entry)
                                 {
                                     return entry.stamp.reference == asset.reference &&
                                            entry.stamp.revision == asset.revision;
                                 });
        if (found == options.staged->end() || !found->bytes ||
            found->bytes->size() != asset.byte_size || !options.storage.accepts(found->stamp))
        {
            scope.fail();
            return {};
        }

        return std::string{reinterpret_cast<const char*>(found->bytes->data()),
                           found->bytes->size()};
    }

    std::optional<streaming::read_result> result;
    streaming::read_stamp stamp{};
    const auto outcome = options.storage
                             .read_full(
                                 {asset.reference, maximum, asset.revision},
                                 [&](streaming::read_stamp completed, streaming::read_result data)
                                 {
                                     stamp = completed;
                                     result.emplace(std::move(data));
                                 },
                                 options.reads)
                             .get();
    if (!outcome.delivered() || !result || !options.storage.accepts(stamp) ||
        std::holds_alternative<streaming::read_failure>(*result) ||
        options.reads.cancellation.stop_requested())
    {
        scope.fail();
        return {};
    }

    const auto& bytes = *std::get<std::shared_ptr<const streaming::asset_bytes>>(*result);
    return std::string{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}
} // namespace atlas::ui_content::detail

namespace atlas::ui_content
{
/// @brief Source context is a persistent ID; catalog paths never enter the document API.
std::optional<document> load(assets::asset_ref source, const construction& options)
{
    if (!assets::is_ui(source.type))
    {
        return {};
    }

    const auto info = options.storage.try_describe(source);
    if (!info.has_value())
    {
        return {};
    }

    const auto text = detail::acquire(*info.value_if(), detail::max_document_bytes, options);
    if (!text)
    {
        return {};
    }

    auto result = parse_xml({*text, assets::format_id(source.id)}, options.diagnostics);
    if (!result || !validate_presentation(result->presentation, source.type))
    {
        return {};
    }

    return result;
}
} // namespace atlas::ui_content
