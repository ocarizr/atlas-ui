/** @file @brief Keyboard and durable source walkthrough through the native workspace shell. */
#include "../../../streaming/temporary_assets.hpp"
#include "asset_files.hpp"
#include "localization_document.hpp"
#include "workspace_shell_test.hpp"

namespace atlas::editor::tests
{
/// @brief Own an isolated project and native editor frame for translation walkthroughs.
class native_localization_workspace : public workspace_shell_test
{
  protected:
    /// @brief Register a small catalog and open it through the workspace shell.
    void SetUp() override
    {
        workspace_shell_test::SetUp();
        repository = open_asset_repository(files.path().parent_path() / "project", jobs, {});
        const auto initial =
            save_localization_asset(*repository, "strings.xml", R"(<localization fallback="en">
          <language tag="en" direction="ltr"><string key="accept">Accept</string>
            <string key="settings">Settings</string></language><language tag="ar" direction="rtl"/>
          </localization>)",
                                    {});
        if (!initial)
        {
            FAIL() << "Unable to load localization document";
        }

        reference = *initial;
        view->bind_assets(*repository, files.path().parent_path() / "project");
        frame();
        invoke("Workspace");
        invoke("Localization");
        invoke("strings.xml");
    }

    /// @brief Retire the bound window before releasing its catalog.
    void TearDown() override
    {
        view.reset();
    }

    streaming::tests::temporary_assets files;     ///< Isolated catalog and copy-on-write sources.
    std::unique_ptr<asset_repository> repository; ///< Outlives the bound editor view.
    assets::asset_ref reference; ///< Stable collection identity across publication.
};

/// @brief Save the selected target after navigating and entering multiline Unicode.
TEST_F(native_localization_workspace, MovesBetweenCellsAndSavesMultilineTranslation)
{
    invoke("ar | accept | Missing");
    key(input::key::down);
    key(input::key::enter);
    const std::array translation{
        input::event{.kind = input::event_kind::text_input, .control = U'\u0646'},
        input::event{.device = {1, input::device_kind::keyboard},
                     .control = static_cast<unsigned>(input::key::enter),
                     .value = {1, 0}},
        input::event{.kind = input::event_kind::text_input, .control = U'\u0635'}};
    frame(translation);
    invoke("Apply text");
    invoke("Save strings.xml");
    const auto& records = repository->snapshot().document().records;
    ASSERT_EQ(records.size(), 1U);
    EXPECT_EQ(records.front().reference, reference);
    const auto reopened =
        localization_document::open(read_registered_source(*repository, records.front(), jobs, {}));
    if (!reopened)
    {
        FAIL() << "Unable to load localization document";
    }

    ASSERT_NE(reopened->authored({"ar", "settings"}), nullptr);
    EXPECT_EQ(reopened->authored({"ar", "settings"})->text, "\u0646\n\u0635");
    EXPECT_EQ(reopened->authored({"ar", "accept"}), nullptr);
}

/// @brief Keep the referenced element reachable at the default native window size.
TEST_F(native_localization_workspace, ContextRemainsReachableInTheInitialWindow)
{
    const auto id = documents.active().document().elements.front().id;
    ASSERT_TRUE(documents.active().edit_element(id,
                                                [](auto& root)
                                                {
                                                    root.accessible = ui::accessible_element{
                                                        .name_key = "accept"};
                                                }));
    state.width = 960;
    state.height = 540;
    frame();
    invoke("ar | accept | Missing");
    invoke("Context");
    EXPECT_EQ(node(id + " · Accessible name").name, id + " · Accessible name");
    invoke("Entry");
    EXPECT_EQ(node("Resolved · en fallback · LTR").name, "Resolved · en fallback · LTR");
}

/// @brief Invalid source text cannot replace the registered catalog revision.
TEST_F(native_localization_workspace, RejectsMalformedSourceBeforePublication)
{
    const auto before = repository->snapshot();
    const auto& accepted = before.document().records.front();
    const auto original = read_registered_source(*repository, accepted, jobs, {});
    bool published = false;
    const auto refused =
        save_localization_asset(*repository, "strings.xml", "<localization/>", reference,
                                [&](assets::asset_ref, const assets::catalog&, const auto&)
                                {
                                    published = true;
                                    return true;
                                });
    EXPECT_FALSE(refused);
    EXPECT_FALSE(published);
    EXPECT_EQ(repository->snapshot().document(), before.document());
    EXPECT_EQ(read_registered_source(*repository, accepted, jobs, {}), original);
}

/// @brief Roll back a rejected source publication while retaining the draft.
TEST_F(native_localization_workspace, FailedPublicationKeepsTheAcceptedSourceAndDraft)
{
    const auto before = repository->snapshot();
    const auto accepted = before.document().records.front();
    auto draft =
        localization_document::open(read_registered_source(*repository, accepted, jobs, {}));
    if (!draft)
    {
        FAIL() << "Unable to load localization document";
    }

    ASSERT_TRUE(draft->edit({"ar", "accept"}, {}, "\u0646\u0639\u0645").has_value());
    const auto xml = draft->xml();
    ASSERT_NE(xml.value_if(), nullptr);
    std::filesystem::path rejected_path;
    EXPECT_FALSE(save_localization_asset(
        *repository, "strings.xml", *xml.value_if(), reference,
        [&](assets::asset_ref, const assets::catalog& candidate, const auto&)
        {
            rejected_path = repository->locate(candidate.document().records.front().source);
            return false;
        }));
    EXPECT_EQ(repository->snapshot().document(), before.document());
    EXPECT_FALSE(std::filesystem::is_regular_file(rejected_path));
    EXPECT_TRUE(draft->dirty());
    const auto resolved = draft->resolve({"ar", "accept"}, localization::plural_category::other);
    ASSERT_NE(resolved.value_if(), nullptr);
    EXPECT_EQ(resolved.value_if()->text, "\u0646\u0639\u0645");
    const auto reopened =
        localization_document::open(read_registered_source(*repository, accepted, jobs, {}));
    if (!reopened)
    {
        FAIL() << "Unable to load localization document";
    }

    EXPECT_EQ(reopened->authored({"ar", "accept"}), nullptr);
}
} // namespace atlas::editor::tests
