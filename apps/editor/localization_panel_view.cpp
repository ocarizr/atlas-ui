/** @file @brief Project collection outline and the horizontally paged translation matrix. */
#include "editor_text_field.hpp"
#include "localization_panel.hpp"
#include <algorithm>
#include <ranges>

namespace atlas::editor
{
namespace
{
constexpr std::array<float, 4> clear{}; ///< Inherit the active panel color.
constexpr std::array<float, 4> surface{0.22F, 0.22F, 0.22F, 1.F}; ///< Shared panel token.
constexpr float row_height = 26.F; ///< Single-line matrix and outline rhythm.

/// @brief Shared section title and stone frame.
void panel(panel_plan& plan, ui::layout_rect area, std::string title)
{
    plan.controls.push_back({area, surface, {}});
    plan.stone_frames.push_back(area);
    plan.controls.push_back({.bounds = {area.x + 6.F, area.y + 3.F, area.width - 12.F, 24.F},
                             .color = surface,
                             .label = std::move(title),
                             .heading = true});
}

/// @brief Match either the stable key or one of the authored source values.
bool matches(const localization::message& value, std::string_view term)
{
    const auto match = [term](const std::optional<std::string>& text)
    {
        return text && text->find(term) != text->npos;
    };
    return value.key.find(term) != value.key.npos || match(value.text) ||
           std::ranges::any_of(value.forms, match);
}

/// @brief Show an explicit matrix state even when no glyphs were authored.
std::string matrix_value(const localization::message* value)
{
    if (!value)
    {
        return "Missing";
    }

    const auto& text = value->text ? value->text : value->forms.back();
    if (!value->text)
    {
        return text && !text->empty() ? "Plural · " + *text : "Plural · Empty other";
    }

    return text && !text->empty() ? *text : "Empty";
}
} // namespace

/// @brief Register a visible action using the shared editor control plan.
void localization_panel::command(panel_plan& plan, ui::layout_rect area, std::string label,
                                 std::string id, operation action, bool enabled, bool selected)
{
    commands_.insert_or_assign(id, std::move(action));
    plan.controls.push_back({.bounds = area,
                             .color = surface,
                             .label = std::move(label),
                             .action = {control_kind::localization, std::move(id)},
                             .color_key = selected ? "accent" : "",
                             .enabled = enabled,
                             .selected = selected});
}

/// @brief Keep collection paging independent of target-language paging.
void localization_panel::outline(panel_plan& plan, ui::layout_rect area)
{
    const auto start = collection_outline(plan, area) + 7.F;
    if (current())
    {
        language_outline(plan, {area.x, start, area.width, area.y + area.height - start});
    }
}

/// @brief Compose saved collections and open drafts in the same outline.
float localization_panel::collection_outline(panel_plan& plan, ui::layout_rect area)
{
    const auto x = area.x + 6.F;
    const auto width = area.width - 12.F;
    auto y = area.y + 32.F;
    const auto row = [&]()
    {
        const auto top = y;
        y += row_height;
        return ui::layout_rect{x, top, width, 23.F};
    };
    command(plan, row(), "New collection", "new",
            [this]
            {
                begin_field("Collection filename", "strings.xml", 160,
                            [this](std::string_view text)
                            {
                                return create(text);
                            });
            });
    constexpr std::size_t collection_count = 3;
    std::vector<std::pair<std::string, operation>> collections;
    for (std::size_t index = 0; index < drafts_.size(); ++index)
    {
        const auto& item = drafts_[index];
        auto label = item.destination.substr(item.destination.find_last_of('/') + 1);
        if (!item.source || item.document.dirty())
        {
            label += " *";
        }

        collections.emplace_back(std::move(label),
                                 [this, index]
                                 {
                                     active_ = index;
                                     reset_selection();
                                 });
    }

    for (const auto& item : repository_.snapshot().document().records)
    {
        const auto reference = item.reference;
        if (reference.type == assets::asset_type::localization &&
            std::ranges::find(drafts_, std::optional{reference}, &draft::source) == drafts_.end())
        {
            collections.emplace_back(
                item.source.path.substr(item.source.path.find_last_of('/') + 1),
                [this, reference]
                {
                    open(reference);
                });
        }
    }

    if (!collections.empty())
    {
        collection_page_ = std::min(collection_page_, (collections.size() - 1) / collection_count);
    }

    for (auto index = collection_page_ * collection_count;
         index < std::min(collections.size(), (collection_page_ + 1) * collection_count); ++index)
    {
        auto& [label, action] = collections[index];
        command(plan, row(), std::move(label), "collection/" + std::to_string(index),
                std::move(action), true, current() && index == active_);
    }

    if (collections.size() > collection_count)
    {
        auto previous = row();
        previous.width *= 0.5F;
        auto next = previous;
        next.x += previous.width;
        command(
            plan, previous, "Previous", "collection-prev",
            [this]
            {
                --collection_page_;
            },
            collection_page_ > 0);
        command(
            plan, next, "Next", "collection-next",
            [this]
            {
                ++collection_page_;
            },
            (collection_page_ + 1) * collection_count < collections.size());
    }

    return y;
}

/// @brief Keep visibility controls attached to the current collection.
void localization_panel::language_outline(panel_plan& plan, ui::layout_rect area)
{
    const auto x = area.x + 6.F;
    const auto width = area.width - 12.F;
    auto y = area.y;
    const auto row = [&]()
    {
        const auto top = y;
        y += row_height;
        return ui::layout_rect{x, top, width, 23.F};
    };
    plan.controls.push_back(
        {.bounds = row(), .color = clear, .label = "Languages", .heading = true});
    const auto& source = current()->document.source();
    plan.controls.push_back({row(), clear, source.fallback + " · Source"});
    command(plan, row(), "Add language", "add-locale",
            [this]
            {
                new_direction_ = localization::text_direction::left_to_right;
                begin_field("Locale tag", {}, 63,
                            [this](std::string_view text)
                            {
                                return accept(current()->document.add_locale(text, new_direction_));
                            });
                field_->locale_tag = true;
            });
    std::vector<const localization::language*> targets;
    for (const auto& language : source.languages)
    {
        if (language.tag != source.fallback)
        {
            targets.push_back(&language);
        }
    }

    const auto capacity = static_cast<std::size_t>(
        std::clamp((area.y + area.height - y - row_height) / row_height, 1.F, 18.F));
    locale_page_ = std::min(locale_page_, targets.empty() ? 0 : (targets.size() - 1) / capacity);
    for (auto index = locale_page_ * capacity;
         index < std::min(targets.size(), (locale_page_ + 1) * capacity); ++index)
    {
        const auto& language = *targets[index];
        const bool visible = !hidden_.contains(language.tag);
        const bool rtl_locale = language.direction == localization::text_direction::right_to_left;
        command(
            plan, row(), std::string{"Show "} + language.tag + (rtl_locale ? " · RTL" : " · LTR"),
            "visibility/" + language.tag,
            [this, tag = language.tag, visible]
            {
                if (visible)
                {
                    hidden_.insert(tag);
                }
                else
                {
                    hidden_.erase(tag);
                }

                ensure_visible_ = true;
            },
            true, visible);
        auto& checkbox = plan.controls.back();
        checkbox.role = accessibility::role::checkbox;
        checkbox.color_key = "control";
        checkbox.authored_caption =
            std::string{visible ? "☑ " : "☐ "} + language.tag + (rtl_locale ? " · RTL" : " · LTR");
    }

    if (targets.size() > capacity)
    {
        auto previous = row();
        previous.width *= 0.5F;
        auto next = previous;
        next.x += previous.width;
        command(
            plan, previous, "Previous", "locale-prev",
            [this]
            {
                --locale_page_;
            },
            locale_page_ > 0);
        command(
            plan, next, "Next", "locale-next",
            [this]
            {
                ++locale_page_;
            },
            (locale_page_ + 1) * capacity < targets.size());
    }
}

/// @brief Build filtered row order and keep the selected identity reachable.
void localization_panel::refresh_matrix(std::size_t capacity, std::size_t target_capacity)
{
    const auto& document = current()->document;
    const auto& source = document.source();
    columns_ = {source.fallback};
    for (const auto& language : source.languages)
    {
        if (language.tag != source.fallback && !hidden_.contains(language.tag))
        {
            columns_.push_back(language.tag);
        }
    }

    keys_.clear();
    const auto* fallback = document.language(source.fallback);
    if (!fallback)
    {
        status_ = "Invalid localization collection";
        return;
    }

    for (const auto& message : fallback->messages)
    {
        if (matches(message, search_.value()) &&
            (!missing_only_ || std::ranges::any_of(columns_ | std::views::drop(1),
                                                   [&](const auto& locale)
                                                   {
                                                       return !document.authored(
                                                           {locale, message.key});
                                                   })))
        {
            keys_.push_back(message.key);
        }
    }

    if (std::ranges::find(columns_, selection_.locale) == columns_.end())
    {
        selection_.locale = columns_.front();
    }

    if (selection_.key.empty() || !document.authored({source.fallback, selection_.key}))
    {
        selection_.key = keys_.empty() ? "" : keys_.front();
        reference_.clear();
    }

    first_row_ = std::min(first_row_, keys_.empty() ? 0 : keys_.size() - 1);
    first_target_ =
        std::min(first_target_,
                 columns_.size() > target_capacity + 1 ? columns_.size() - target_capacity - 1 : 0);
    if (ensure_visible_)
    {
        const auto reveal = [](std::size_t start, std::size_t selected, std::size_t count)
        {
            return std::clamp(start, selected >= count ? selected - count + 1 : 0, selected);
        };
        const auto row = std::ranges::find(keys_, selection_.key);
        const auto target = std::ranges::find(columns_, selection_.locale);
        if (row != keys_.end())
        {
            first_row_ =
                reveal(first_row_, static_cast<std::size_t>(row - keys_.begin()), capacity);
        }

        if (target != columns_.begin() && target != columns_.end())
        {
            first_target_ =
                reveal(first_target_, static_cast<std::size_t>(target - columns_.begin() - 1),
                       target_capacity);
        }
    }

    ensure_visible_ = false;
}

/// @brief Keep source columns fixed while target locales and keys page independently.
void localization_panel::matrix(panel_plan& plan, ui::layout_rect area)
{
    const auto x = area.x + 6.F;
    const auto width = area.width - 12.F;
    auto y = area.y + 32.F;
    const auto clear_width = search_.value().empty() ? 0.F : 30.F;
    const auto search_width = width - 136.F - clear_width;
    command(plan, {x, y, search_width, 24.F}, "Search keys or source text", "search",
            [this]
            {
                focus_ = control_action{control_kind::localization, "search"};
            });
    if (!search_.value().empty())
    {
        plan.controls.back().label = "Search  " + std::string{search_.value()};
        command(plan, {x + search_width + 2.F, y, clear_width - 2.F, 24.F}, "Clear search",
                "search-clear",
                [this]
                {
                    search_.clear();
                    ensure_visible_ = true;
                    focus_ = control_action{control_kind::localization, "search"};
                });
        plan.controls.back().authored_caption = "×";
    }

    command(
        plan, {x + search_width + clear_width + 4.F, y, 132.F, 24.F},
        missing_only_ ? "Missing only ✓" : "Missing only", "missing",
        [this]
        {
            missing_only_ = !missing_only_;
            ensure_visible_ = true;
        },
        true, missing_only_);
    y += row_height + 5.F;
    const auto key_width = std::clamp(width * 0.29F, 95.F, 225.F);
    const auto available = static_cast<std::size_t>(std::max(1.F, (width - key_width) / 109.F));
    const auto targets = std::max<std::size_t>(1, available - 1);
    const auto capacity = static_cast<std::size_t>(
        std::max(1.F, (area.y + area.height - y - 2.F * row_height - 8.F) / row_height));
    refresh_matrix(capacity, targets);
    const auto count = std::min(targets, columns_.size() - 1 - first_target_);
    matrix_rows(plan, {x, y, width, area.height},
                {.key_width = key_width, .capacity = capacity, .targets = count});

    y = area.y + area.height - row_height;
    const auto page_width = std::min(90.F, width / 4.F - 2.F);
    command(
        plan, {x, y, page_width, 22.F}, "Keys ↑", "rows-prev",
        [this, capacity]
        {
            first_row_ -= std::min(first_row_, capacity);
        },
        first_row_ > 0);
    command(
        plan, {x + page_width + 2.F, y, page_width, 22.F}, "Keys ↓", "rows-next",
        [this, capacity]
        {
            first_row_ += capacity;
        },
        first_row_ + capacity < keys_.size());
    command(
        plan, {x + width - 2.F * page_width - 2.F, y, page_width, 22.F}, "Locales ←",
        "targets-prev",
        [this, targets]
        {
            first_target_ -= std::min(first_target_, targets);
        },
        first_target_ > 0);
    command(
        plan, {x + width - page_width, y, page_width, 22.F}, "Locales →", "targets-next",
        [this, targets]
        {
            first_target_ += targets;
        },
        first_target_ + count + 1 < columns_.size());
}

/// @brief Compose the source and target cells with stable identities and frozen columns.
void localization_panel::matrix_rows(panel_plan& plan, ui::layout_rect area, matrix_page page)
{
    const auto& document = current()->document;
    const auto x = area.x;
    const auto width = area.width;
    auto y = area.y;
    const auto [key_width, capacity, count] = page;
    const auto value_width = (width - key_width) / static_cast<float>(count + 1);
    plan.controls.push_back({{x, y, key_width, 23.F}, surface, "Key"});
    for (std::size_t column = 0; column <= count; ++column)
    {
        const auto& locale = columns_[column == 0 ? 0 : first_target_ + column];
        plan.controls.push_back(
            {{x + key_width + static_cast<float>(column) * value_width, y, value_width, 23.F},
             surface,
             locale + (column == 0 ? " · Source" : "")});
    }

    y += row_height;
    for (auto index = first_row_; index < std::min(first_row_ + capacity, keys_.size()); ++index)
    {
        const auto& key = keys_[index];
        plan.controls.push_back({{x, y, key_width, 23.F}, surface, key});
        plan.controls.back().ellipsis = true;
        for (std::size_t column = 0; column <= count; ++column)
        {
            const auto& locale = columns_[column == 0 ? 0 : first_target_ + column];
            const auto* raw = document.authored({locale, key});
            auto caption = path_excerpt(matrix_value(raw), 384);
            std::ranges::replace(caption, '\n', ' ');
            auto label = locale;
            label.append(" | ").append(key).append(" | ").append(caption);
            command(
                plan,
                {x + key_width + static_cast<float>(column) * value_width, y, value_width - 2.F,
                 23.F},
                std::move(label), cell_id({locale, key}),
                [this, picked = cell{key, locale}]
                {
                    (void)select(picked);
                },
                true, selection_.key == key && selection_.locale == locale);
            auto& item = plan.controls.back();
            item.authored_caption = std::move(caption);
            const auto* language = document.language(locale);
            item.right_to_left = raw && raw->text && !raw->text->empty() && language &&
                                 language->direction == localization::text_direction::right_to_left;
            item.locale = locale;
            item.ellipsis = true;
        }

        y += row_height;
    }

    if (keys_.empty())
    {
        plan.controls.push_back(
            {{x, y, width, 24.F},
             clear,
             missing_only_ ? "No missing translations in visible locales" : "No matching keys"});
    }
}

/// @brief Arrange the outline, matrix and Inspector for the current viewport.
void localization_panel::append(panel_plan& plan, ui::layout_rect area, document_session& widget,
                                ui::layout_engine& layout)
{
    commands_.clear();
    plan.tool = ui::paint_snapshot{};
    if (area.width < 740.F || area.height < 310.F)
    {
        panel(plan, area, "Enlarge the window to edit translations");
        return;
    }

    const auto left = std::clamp(area.width * 0.17F, 156.F, 230.F);
    const auto right = std::clamp(area.width * 0.29F, 255.F, 392.F);
    const auto middle = area.width - left - right - 12.F;
    const ui::layout_rect sources{area.x, area.y, left, area.height};
    const ui::layout_rect entry{area.x + left + middle + 12.F, area.y, right, area.height};
    ui::layout_rect table{area.x + left + 6.F, area.y, middle, area.height};
    std::optional<ui::layout_rect> preview;
    if (current() && area.height >= 410.F)
    {
        const auto height = std::clamp(area.height * 0.36F, 139.F, 255.F);
        table.height -= height + 6.F;
        preview = ui::layout_rect{table.x, table.y + table.height + 6.F, table.width, height};
    }

    panel(plan, sources, "Collections");
    panel(plan, table, "Translation matrix");
    panel(plan, entry, "Entry Inspector");
    outline(plan, sources);
    if (current())
    {
        matrix(plan, table);
    }

    auto details = entry;
    if (current() && !preview)
    {
        const auto tab_width = (entry.width - 16.F) * 0.5F;
        const auto add_tab = [&](float x, std::string label, bool context_tab)
        {
            command(
                plan, {x, entry.y + 31.F, tab_width, 23.F}, std::move(label),
                context_tab ? "context-tab" : "entry-tab",
                [this, context_tab]
                {
                    compact_context_ = context_tab;
                },
                !field_, compact_context_ == context_tab);
            plan.controls.back().role = accessibility::role::tab;
        };
        add_tab(entry.x + 6.F, "Entry", false);
        add_tab(entry.x + 10.F + tab_width, "Context", true);
        details.y += 27.F;
        details.height -= 27.F;
    }

    if (!preview && current() && compact_context_ && !field_)
    {
        context(plan, details, widget, layout);
    }
    else
    {
        inspector(plan, details);
    }

    if (preview)
    {
        panel(plan, *preview, "Context preview");
        context(plan, *preview, widget, layout);
    }
}
} // namespace atlas::editor
