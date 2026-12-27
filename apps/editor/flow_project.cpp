/** @file @brief Streamer-only acquisition on explicit graph open/discovery, never CPU workers. */
#include "flow_project.hpp"
#include "document_file.hpp"
#include "flow_file.hpp"
#include <algorithm>
#include <atlas/jobs/execution.hpp>
#include <set>

namespace atlas::editor
{
/// @brief Source and recovery remain separate even when reopening after a malformed source write.
std::unique_ptr<editor_flow::persistence>
open_flow_document(const std::filesystem::path& path, jobs::job_system& jobs,
                   const diagnostics::services& sinks, bool recover,
                   const application::project_descriptor* project)
{
    auto storage = make_flow_storage(jobs, sinks);
    if (project)
    {
        const auto authorize = [project](const auto& file)
        {
            return application::authorize_project_source(*project, "flow", file);
        };
        storage.read = [authorize, read = std::move(storage.read)](const auto& file)
        {
            const auto target = authorize(file);
            return target ? read(*target) : std::optional{std::string{}};
        };
        storage.write = [authorize, write = std::move(storage.write)](const auto& file, auto bytes)
        {
            const auto target = authorize(file);
            return target && write(*target, bytes);
        };
        storage.remove = [authorize, remove = std::move(storage.remove)](const auto& file)
        {
            const auto target = authorize(file);
            return target && remove(*target);
        };
    }

    if (recover || document_exists(path))
    {
        auto owner =
            std::make_unique<editor_flow::persistence>(path, std::move(storage), recover, sinks);
        if (!owner->valid())
        {
            return {};
        }

        return owner;
    }

    editor_flow::document initial;
    initial.id = "flow";
    initial.graph.regions.push_back({"viewport", "", ""});
    auto owner = std::make_unique<editor_flow::persistence>(path, std::move(initial),
                                                            std::move(storage), sinks, true);
    if (!owner->valid())
    {
        return {};
    }

    return owner;
}

/// @brief Read a bounded script closure through typed streaming before isolated registry discovery.
bool load_flow_module(editor_view& view, assets::asset_ref entry, const assets::catalog& catalog,
                      streaming::catalog_streamer& storage)
{
    const auto& records = catalog.document().records;
    std::vector<assets::asset_ref> pending{entry};
    std::set<assets::asset_ref> visited;
    std::vector<scripting::source_asset> sources;
    while (!pending.empty())
    {
        const auto reference = pending.back();
        pending.pop_back();
        if (!visited.insert(reference).second)
        {
            continue;
        }

        if (!jobs::is_coordinator_thread() || visited.size() > 64 ||
            reference.type != assets::asset_type::script)
        {
            return false;
        }

        const auto record = std::ranges::find(records, reference, &assets::asset_record::reference);
        if (record == records.end())
        {
            return false;
        }

        const auto metadata = storage.try_metadata(reference);
        if (!metadata.has_value())
        {
            return false;
        }

        const auto& info = *metadata.value_if();
        const auto maximum = scripting::session_limits{}.max_source_bytes;
        if (!info.byte_size || info.byte_size > maximum)
        {
            return false;
        }

        std::optional<streaming::read_result> result;
        streaming::read_stamp stamp{};
        auto admission = storage.try_read_full({reference, maximum, info.stamp.revision},
                                               [&](auto completed, auto data)
                                               {
                                                   stamp = completed;
                                                   result.emplace(std::move(data));
                                               });
        if (!admission.has_value())
        {
            return false;
        }

        const auto outcome = admission.value_if()->get();
        if (!outcome.delivered() || !result || !storage.accepts(stamp) ||
            std::holds_alternative<streaming::read_failure>(*result))
        {
            return false;
        }

        const auto& bytes = *std::get<std::shared_ptr<const streaming::asset_bytes>>(*result);
        sources.push_back({assets::format_id(reference.id),
                           stamp.revision,
                           "@" + record->source.path,
                           {reinterpret_cast<const char*>(bytes.data()), bytes.size()}});
        pending.insert(pending.end(), record->dependencies.begin(), record->dependencies.end());
    }

    return view.bind_flow_module(sources, {assets::format_id(entry.id), {"project"}});
}
} // namespace atlas::editor
