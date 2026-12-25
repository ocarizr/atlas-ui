/** @file @brief Catalog-backed ViewModel drafts, source navigation and editor controls. */
#include "view_model_panel.hpp"
#include "asset_files.hpp"
#include "document_file.hpp"
#include "editor_text_field.hpp"
#include <algorithm>
#include <atlas/mvvm_content/document.hpp>
#include <atlas/ui_mvvm/item_binding.hpp>

namespace atlas::editor
{
namespace
{
/// @brief Catalog type of every schema source.
constexpr auto model_type = assets::asset_type::view_model;
/// @brief Opaque workspace background.
constexpr std::array<float, 4> surface{0.075F, 0.105F, 0.15F, 1.F};
/// @brief Interactive row background.
constexpr std::array<float, 4> button{0.14F, 0.21F, 0.30F, 1.F};

/// @brief Preserve every previously admitted property range for a default-only revision.
bool admits(const mvvm::value& value, ui::property property)
{
    return ui_mvvm::convert_property(value, property).has_value();
}

/// @brief Consumers identify fields by name and type. Default updates keep their valid ranges.
bool preserves_field_contracts(const mvvm::definition& before, const mvvm::definition& after)
{
    for (const auto& field : before.fields)
    {
        const auto next =
            std::ranges::find(after.fields, field.name, &mvvm::field_definition::name);
        if (next == after.fields.end() || next->initial.index() != field.initial.index())
        {
            return false;
        }

        for (auto property : {ui::property::width, ui::property::height, ui::property::opacity,
                              ui::property::visible})
        {
            if (admits(field.initial, property) && !admits(next->initial, property))
            {
                return false;
            }
        }
    }

    // Signal signatures and collection contracts require an explicit consumer migration.
    auto protocols_before = before;
    auto protocols_after = after;
    protocols_before.fields.clear();
    protocols_after.fields.clear();
    const auto prior = mvvm_content::try_write_xml(protocols_before);
    const auto candidate = mvvm_content::try_write_xml(protocols_after);
    return prior.has_value() && candidate.has_value() && *prior.value_if() == *candidate.value_if();
}
} // namespace

/// @brief Retain the project's storage and mount services.
view_model_panel::view_model_panel(
    asset_repository& repository, jobs::job_system& jobs, diagnostics::services sinks,
    std::function<std::shared_ptr<streaming::catalog_streamer>()> mount)
    : repository_{repository}, jobs_{jobs}, sinks_{std::move(sinks)}, mount_{std::move(mount)}
{
}

/// @brief Pair a rendered command with its owner action.
void view_model_panel::command(panel_plan& plan, ui::layout_rect row, std::string label,
                               std::string id, operation activate, bool enabled)
{
    commands_.emplace(id, std::move(activate));
    plan.controls.push_back({.bounds = row,
                             .color = button,
                             .label = std::move(label),
                             .action = {control_kind::view_model, std::move(id)},
                             .enabled = enabled});
}

/// @brief Create a bounded text entry for a typed field.
void view_model_panel::field(panel_plan& plan, ui::layout_rect row, std::string label,
                             std::string value, const std::string& id, edit apply)
{
    label += " | " + (editing_ == id ? std::string{text_.value()} : value);
    command(plan, row, std::move(label), id,
            [this, field_id = std::string{id}, value = std::move(value), apply = std::move(apply)]
            {
                if (!admit_field(text_.begin(value), status_))
                {
                    return;
                }

                text_.select_all();
                editing_ = field_id;
                apply_ = apply;
            });
}

/// @brief Reset schema-specific selection when changing documents.
void view_model_panel::reset_selection()
{
    row_ = member_ = record_ = 0;
    context_.clear();
    editing_.clear();
    apply_ = {};
}

/// @brief Open a streamed source or focus its existing draft.
void view_model_panel::open(assets::asset_ref reference)
{
    const auto found = std::ranges::find(drafts_, reference, &draft::reference);
    if (found != drafts_.end())
    {
        active_ = static_cast<std::size_t>(found - drafts_.begin());
    }
    else
    {
        if (drafts_.size() == 16)
        {
            status_ = "ViewModel document capacity reached";
            return;
        }

        const auto rows = repository_.browse(model_type);
        const auto asset =
            std::ranges::find_if(rows,
                                 [reference](const auto& row)
                                 {
                                     return row.record.reference == reference && !row.missing;
                                 });
        if (asset == rows.end())
        {
            status_ = "ViewModel source is unavailable";
            return;
        }

        const auto bytes =
            read_editor_source(repository_.locate(asset->record.source), jobs_, sinks_);
        auto parsed = mvvm_content::try_parse_xml(bytes);
        auto opened = parsed.has_value()
                          ? view_model_document::open(std::move(*parsed.value_if()), true)
                          : std::nullopt;
        if (!opened)
        {
            status_ = "Invalid ViewModel source";
            return;
        }

        drafts_.push_back(
            {std::move(*opened), asset->record.source.path, reference, asset->record.revision});
        active_ = drafts_.size() - 1;
    }

    reset_selection();
}

/// @brief Borrow the active schema for composition.
const mvvm::definition& view_model_panel::definition() const
{
    return drafts_.at(active_).document.definition();
}

/// @brief Mutate a private source and publish it after validation.
void view_model_panel::change(const std::function<void(mvvm::definition&)>& update)
{
    auto next = definition();
    status_.clear();
    update(next);
    if (!status_.empty())
    {
        return;
    }

    if (!drafts_.at(active_).document.replace(std::move(next)))
    {
        status_ = "ViewModel edit was rejected";
    }
}

/// @brief Resolve a revision-specific checkpoint in the schema root.
std::filesystem::path view_model_panel::recovery_path() const
{
    const auto& draft = drafts_.at(active_);
    auto destination = draft.destination;
    if (draft.reference)
    {
        auto id = assets::format_id(draft.reference->id);
        std::ranges::replace(id, ':', '_');
        destination = id + "_" + std::to_string(draft.saved_revision);
    }

    return repository_.locate(
        {std::string{assets::format_type(model_type)}, destination + ".atlas-recovery.xml"});
}

/// @brief Persist a schema after validating revision and consumer constraints.
void view_model_panel::save(document_session& widget)
{
    auto& active = drafts_.at(active_);
    if (!active.document.dirty())
    {
        return;
    }

    if (!std::string_view{active.destination}.ends_with(".xml"))
    {
        status_ = "Enter a project-relative .xml destination";
        return;
    }

    if (active.reference)
    {
        const auto sources = repository_.snapshot().document().records;
        const auto previous =
            std::ranges::find(sources, *active.reference, &assets::asset_record::reference);
        if (previous == sources.end() || previous->revision != active.saved_revision)
        {
            status_ = "The saved ViewModel revision changed while this draft was open";
            return;
        }

        if (widget_references_ || !repository_.dependents(*active.reference).empty())
        {
            const auto path = repository_.locate(previous->source);
            const auto prior = mvvm_content::try_parse_xml(read_editor_source(path, jobs_, sinks_));
            if (!prior.has_value() || !preserves_field_contracts(*prior.value_if(), definition()))
            {
                status_ =
                    "Schema migration required. Review References. The draft remains unsaved.";
                return;
            }
        }
    }

    const auto xml = mvvm_content::try_write_xml(definition());
    if (!xml.has_value())
    {
        status_ = "ViewModel serialization failed";
        return;
    }

    const auto saved =
        save_view_model_asset(repository_, active.destination, *xml.value_if(), active.reference);
    if (!saved)
    {
        status_ = "ViewModel write failed";
        return;
    }

    const auto info = repository_.snapshot().try_resolve(*saved);
    if (!info.has_value())
    {
        status_ = "Saved ViewModel unavailable";
        return;
    }

    active.reference = saved;
    active.document.mark_saved();
    active.saved_revision = info.value_if()->revision;
    status_ = "ViewModel saved";
    if (widget_references_)
    {
        if (!widget.refresh_assets(mount_()))
        {
            status_ += " | Preview refresh failed";
        }
    }
}

/// @brief Dispatch commands outside the input tree callbacks.
void view_model_panel::execute(std::string_view name, std::uint64_t document_owner)
{
    status_.clear();
    if (const auto found = commands_.find(name);
        command_owner_ == document_owner && found != commands_.end())
    {
        found->second();
    }
}

/// @brief Discard commands from the previous chrome composition.
void view_model_panel::begin_panel_frame()
{
    commands_.clear();
    command_owner_ = 0;
}

/// @brief Consume committed Unicode and explicit draft submission.
bool view_model_panel::input(std::span<const input::event> events)
{
    if (editing_.empty() || events.empty())
    {
        return false;
    }

    for (const auto& event : events)
    {
        if (editing_.empty())
        {
            break;
        }

        if (event.kind == input::event_kind::text_input)
        {
            (void)text_.append(static_cast<char32_t>(event.control));
        }
        else if (event.kind == input::event_kind::focus_lost ||
                 event.kind == input::event_kind::source_reset)
        {
            editing_.clear();
        }
        else if (event.device.kind == input::device_kind::keyboard &&
                 event.kind == input::event_kind::control_changed && event.value.x != 0)
        {
            switch (event.control)
            {
                case 8:
                    text_.backspace();
                    break;
                case 27:
                    editing_.clear();
                    break;
                case 13:
                    status_.clear();
                    apply_(text_.value());
                    if (status_.empty())
                    {
                        editing_.clear();
                    }
                    break;
                default:
                    break;
            }
        }
    }

    return true;
}

/// @brief List independent drafts and unopened catalog sources without duplicate entries.
void view_model_panel::append_sources(panel_plan& plan, ui::layout_rect area)
{
    command(plan, {area.x, area.y, area.width, 23}, "New ViewModel", "new",
            [this]
            {
                if (drafts_.size() == 16)
                {
                    status_ = "ViewModel document capacity reached";
                    return;
                }

                auto opened = view_model_document::open({"view_model"});
                if (!opened)
                {
                    status_ = "ViewModel draft could not be created";
                    return;
                }

                drafts_.push_back({std::move(*opened), "view_model.xml", {}});
                active_ = drafts_.size() - 1;
                tab_ = tab::fields;
                reset_selection();
            });

    auto y = area.y + 26.F;
    const auto capacity = static_cast<std::size_t>(std::max(1.F, (area.height - 84.F) / 26.F));
    auto sources = repository_.browse(model_type);
    std::erase_if(sources,
                  [&](const auto& source)
                  {
                      return std::ranges::find(drafts_, source.record.reference,
                                               &draft::reference) != drafts_.end();
                  });
    const auto count = drafts_.size() + sources.size();
    const auto pages = std::max(std::size_t{1}, (count + capacity - 1) / capacity);
    source_page_ %= pages;
    for (auto index = source_page_ * capacity;
         index < std::min(count, (source_page_ + 1) * capacity); ++index)
    {
        if (index < drafts_.size())
        {
            const auto& draft = drafts_[index];
            command(plan, {area.x, y, area.width, 23},
                    draft.document.definition().name + (draft.document.dirty() ? " *" : ""),
                    "draft:" + std::to_string(index),
                    [this, index]
                    {
                        active_ = index;
                        reset_selection();
                    });
            plan.controls.back().selected = active_ == index;
            if (active_ == index)
            {
                plan.controls.back().color_key = "accent";
            }
        }
        else
        {
            const auto& source = sources[index - drafts_.size()];
            command(
                plan, {area.x, y, area.width, 23}, source.record.source.path,
                "open:" + assets::format_id(source.record.reference.id),
                [this, reference = source.record.reference]
                {
                    open(reference);
                },
                !source.missing);
        }

        y += 26.F;
    }

    if (pages > 1)
    {
        command(plan, {area.x, y, area.width, 23}, "More sources", "more-sources",
                [this]
                {
                    ++source_page_;
                });
    }
}

/// @brief Route Save and history commands to the active ViewModel source.
void view_model_panel::append_document_commands(panel_plan& plan, ui::layout_rect area,
                                                document_session& widget)
{
    const auto& draft = drafts_.at(active_);
    widget_references_ = draft.reference && widget.references_asset(*draft.reference);
    const auto third = (area.width - 8.F) / 3.F;
    command(
        plan, {area.x, area.y, third, 23}, "Save ViewModel", "save",
        [this, &widget]
        {
            save(widget);
        },
        draft.document.dirty());
    command(
        plan, {area.x + third + 4.F, area.y, third, 23}, "Undo", "undo",
        [this]
        {
            (void)drafts_[active_].document.undo();
            reset_selection();
        },
        draft.document.can_undo());
    command(
        plan, {area.x + (third + 4.F) * 2.F, area.y, third, 23}, "Redo", "redo",
        [this]
        {
            (void)drafts_[active_].document.redo();
            reset_selection();
        },
        draft.document.can_redo());
}

/// @brief Store or restore the checkpoint for the currently saved source generation.
void view_model_panel::append_recovery_commands(panel_plan& plan, ui::layout_rect area)
{
    const auto half = area.width / 2.F - 2.F;
    command(plan, {area.x, area.y, half, 23}, "Checkpoint", "checkpoint",
            [this]
            {
                const auto xml = mvvm_content::try_write_xml(definition());
                if (!xml.has_value())
                {
                    status_ = "ViewModel serialization failed";
                    return;
                }

                if (!write_editor_source(recovery_path(), *xml.value_if()))
                {
                    status_ = "ViewModel recovery checkpoint failed";
                    return;
                }

                status_ = "ViewModel recovery checkpoint saved";
            });
    command(plan, {area.x + half + 4.F, area.y, half, 23}, "Recover draft", "recover",
            [this]
            {
                const auto path = recovery_path();
                if (!document_exists(path))
                {
                    status_ = "No recovery checkpoint for this source revision";
                    return;
                }

                auto recovered =
                    mvvm_content::try_parse_xml(read_editor_source(path, jobs_, sinks_));
                if (!recovered.has_value() ||
                    !drafts_.at(active_).document.replace(std::move(*recovered.value_if())))
                {
                    status_ = "ViewModel recovery checkpoint rejected";
                    return;
                }

                reset_selection();
                status_ = "ViewModel recovery draft restored";
            });
}

/// @brief Offer source metadata, recovery and context attachment above declaration properties.
ui::layout_rect view_model_panel::append_source_properties(panel_plan& plan, ui::layout_rect area,
                                                           document_session& widget, bool compact)
{
    const auto& draft = drafts_.at(active_);
    if (!compact)
    {
        field(plan, {area.x, area.y + 26.F, area.width, 23}, "Model", definition().name,
              "model-name",
              [this](auto value)
              {
                  change(
                      [&](auto& source)
                      {
                          source.name = value;
                      });
              });
    }

    auto offset = compact ? 26.F : 52.F;
    if (!draft.reference)
    {
        field(plan, {area.x, area.y + offset, area.width, 23}, "Destination", draft.destination,
              "destination",
              [this](auto value)
              {
                  drafts_[active_].destination = value;
              });
        offset += 26.F;
    }

    if (!compact && area.height >= 260.F)
    {
        append_recovery_commands(plan, {area.x, area.y + offset, area.width, 23.F});
        offset += 26.F;
    }

    if (area.height >= 164.F && draft.reference)
    {
        field(plan, {area.x, area.y + offset, area.width, 23}, "Context",
              context_.empty() ? definition().name : context_, "context-name",
              [this](auto value)
              {
                  context_ = value;
              });
        offset += 26.F;
        command(
            plan, {area.x, area.y + offset, area.width, 23}, "Attach to current widget", "attach",
            [this, &widget, reference = *draft.reference]
            {
                const auto& name = context_.empty() ? definition().name : context_;
                if (!widget.attach_model({name, reference}, mount_()))
                {
                    status_ = "Could not attach ViewModel";
                    return;
                }

                status_ = "ViewModel attached as " + name;
            },
            !draft.document.dirty());
        offset += 26.F;
    }

    return {area.x, area.y + offset, area.width, area.height - offset - 30.F};
}

/// @brief Compose source, declaration and Inspector columns using the shared workspace chrome.
void view_model_panel::append(panel_plan& plan, ui::layout_rect area, document_session& widget,
                              bool compact)
{
    command_owner_ = widget.identity();
    if (area.width < 450.F || area.height < 84.F)
    {
        return;
    }

    plan.controls.push_back({area, surface, {}});
    plan.stone_frames.push_back(area);
    const auto usable = area.width - 24.F;
    const auto left_width = usable * 0.20F;
    const auto table_width = usable * 0.50F;
    const auto width = usable - left_width - table_width;
    const auto top = area.y + 5.F;
    const auto outline = area.x + 5.F;
    const auto table = outline + left_width + 5.F;
    const auto inspector = table + table_width + 5.F;
    append_sources(plan, {outline, top, left_width, area.height});

    if (compact)
    {
        command(plan, {inspector, top, width, 23}, "Content Browser", "dock-close",
                [this]
                {
                    docked = false;
                    editing_.clear();
                });
    }
    else
    {
        plan.controls.push_back({.bounds = {inspector, top, width, 23},
                                 .color = button,
                                 .label = "Widget settings",
                                 .action = {control_kind::view_model, "widget-settings"},
                                 .selected = settings});
        if (settings)
        {
            append_widget_settings(plan, {inspector - 8.F, top, width + 16.F, area.height - 5.F},
                                   widget);
        }
    }

    if (drafts_.empty())
    {
        return;
    }

    append_document_commands(plan, {table, top, table_width, 23.F}, widget);
    const ui::layout_rect declarations_area{table, top + 26.F, table_width, area.height - 56.F};
    const auto properties =
        area.height >= 112.F && (compact || !settings)
            ? append_source_properties(plan, {inspector, top, width, area.height}, widget, compact)
            : ui::layout_rect{};
    declarations(plan, declarations_area, widget, properties);

    if (!status_.empty())
    {
        plan.controls.push_back(
            {{table, area.y + area.height - 25.F, table_width + width, 23}, surface, status_});
    }
}
} // namespace atlas::editor
