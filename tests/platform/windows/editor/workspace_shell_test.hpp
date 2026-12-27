/** @file @brief Shared workspace shell editor fixture for Windows walkthroughs. */
#pragma once
#include "editor_view.hpp"
#include "workspace_shell.hpp"
#include <algorithm>
#include <gtest/gtest.h>
#include <map>

namespace atlas::editor::tests
{
/// @brief Exercise the real Atlas chrome with isolated storage and immutable semantic snapshots.
class workspace_shell_test : public testing::Test
{
  protected:
    /// @brief Start with an unsaved first document and a distinct clean active document.
    void SetUp() override
    {
        first = documents.open("first.xml");
        ASSERT_TRUE(documents.active().apply(edit_kind::add_child));
        selected = documents.active().selected();
        second = documents.open("second.xml");
        view = std::make_unique<editor_view>(documents, jobs, diagnostics::services{});
        view->enable_workspace_shell({},
                                     [&](std::string_view bytes)
                                     {
                                         if (reject_preferences)
                                         {
                                             return false;
                                         }

                                         preferences = bytes;
                                         return true;
                                     });
        view->bind_accessibility(channel);
        frame();
    }

    /// @brief Draw and publish the same semantic frame as the native window.
    void frame(std::span<const input::event> events = {})
    {
        view->accessibility_coordinates({.scale = state.dpi_scale});
        (void)view->snapshot(state, events);
    }

    /// @brief Inspect absence without treating hidden controls as fixture failures.
    bool has_node(std::string_view label) const
    {
        const auto snapshot = channel->read();
        const auto nodes = snapshot->nodes();
        return std::ranges::find(nodes, label, &accessibility::node::name) != nodes.end();
    }

    /// @brief Copy the current named element before retiring its owning snapshot.
    accessibility::node node(std::string_view label)
    {
        const auto snapshot = channel->read();
        const auto found = std::ranges::find(snapshot->nodes(), label, &accessibility::node::name);
        if (found == snapshot->nodes().end())
        {
            ADD_FAILURE() << "Missing workspace control: " << label;
            return {};
        }

        return *found;
    }

    /// @brief Perform the command a native accessibility client would request.
    void invoke(std::string_view label)
    {
        const auto target = node(label);
        ASSERT_TRUE(channel->request({target.id, target.select ? accessibility::action::select
                                                               : accessibility::action::invoke}));
        frame();
    }

    /// @brief Deliver ordered physical key press and release to Atlas input.
    void key(input::key code)
    {
        const std::array events{input::event{.device = {1, input::device_kind::keyboard},
                                             .control = static_cast<unsigned>(code),
                                             .value = {1, 0}},
                                input::event{.device = {1, input::device_kind::keyboard},
                                             .control = static_cast<unsigned>(code)}};
        frame(events);
    }

    /// @brief Edit a visible Inspector field through its real text and keyboard routes.
    void edit_field(std::string_view label, std::u32string_view text)
    {
        invoke(label);
        std::vector<input::event> events;
        for (const auto character : text)
        {
            events.push_back({.kind = input::event_kind::text_input,
                              .control = static_cast<unsigned>(character)});
        }

        frame(events);
        key(input::key::enter);
    }

    /// @brief Send committed Unicode followed by physical keyboard submission.
    void name_layout(std::u32string_view name)
    {
        invoke("Save Layout As");
        std::vector<input::event> events;
        for (const auto character : name)
        {
            events.push_back({.kind = input::event_kind::text_input,
                              .control = static_cast<unsigned>(character)});
        }

        frame(events);
        key(input::key::enter);
    }

    jobs::job_system jobs{2}; ///< Outlives all composition owners.
    /// @brief Typed preview mount with no external assets.
    streaming::catalog_streamer storage{
        jobs,
        assets::catalog::compile({assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23")}),
        {}};
    std::map<std::filesystem::path, ui_content::document> sources; ///< Saved fixture sources.
    /// @brief In-memory UI source storage.
    document_workspace documents{
        {storage},
        {[this](const auto& path) -> std::optional<ui_content::document>
         {
             if (const auto found = sources.find(path); found != sources.end())
             {
                 return found->second;
             }

             return path.filename().string().ends_with(".atlas-recovery.xml")
                        ? std::nullopt
                        : std::optional{new_document()};
         },
         [this](const auto& path, const auto& source)
         {
             sources.insert_or_assign(path, source);
             return true;
         },
         [this](const auto& path)
         {
             sources.erase(path);
             return true;
         }}};
    /// @brief Session-local assistive request ingress and snapshot.
    std::shared_ptr<accessibility::channel> channel = std::make_shared<accessibility::channel>();
    std::string preferences;                        ///< Last atomically written preference bytes.
    bool reject_preferences = false;                ///< Inject a storage write failure.
    std::uint64_t first = 0;                        ///< Dirty UI document identity.
    std::uint64_t second = 0;                       ///< Initially active UI document identity.
    std::string selected;                           ///< Original selection in the dirty document.
    window::window_state state{1280, 900, 1};       ///< Physical extent and DPI scale.
    std::string saved_graph;                        ///< Last serialized graph source.
    std::unique_ptr<editor_flow::persistence> flow; ///< Optional separate graph owner.
    std::unique_ptr<editor_view> view;              ///< Retired before either document owner.
};
} // namespace atlas::editor::tests
