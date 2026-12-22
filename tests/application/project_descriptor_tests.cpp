/** @file @brief Project ownership, version and relocation contracts. */
#include "../streaming/temporary_assets.hpp"
#include <atlas/application/project_descriptor.hpp>
#include <gtest/gtest.h>

namespace atlas::application::tests
{
/// @brief Check that typed defaults resolve beside the descriptor without writes.
TEST(project_descriptor_test, ResolvesTypedDefaultsBesideTheDescriptor)
{
    streaming::tests::temporary_assets files;
    const auto root = files.path().parent_path();
    const auto descriptor = parse_project_descriptor("version: 1", root / "atlas.project.yaml");
    const auto canonical = std::filesystem::canonical(root);
    EXPECT_EQ(descriptor.source_root("ui"), canonical / "content/ui");
    EXPECT_EQ(descriptor.source_root("view_model"), canonical / "content/view_models");
    EXPECT_EQ(descriptor.source_root("script"), canonical / "content/scripts/ui");
    EXPECT_EQ(descriptor.source_root("application_script"),
              canonical / "content/scripts/application");
    EXPECT_EQ(descriptor.source_root("shader"), canonical / "content/shaders");
    EXPECT_EQ(descriptor.catalog(), canonical / "atlas.catalog.xml");
    EXPECT_FALSE(std::filesystem::exists(canonical / "content"));
}

/// @brief Resolve different consumer layouts independently and reopen after relocation.
TEST(project_descriptor_test, IndependentProjectsAndRelocationUseTheirOwnDescriptor)
{
    streaming::tests::temporary_assets files;
    const auto root = files.path().parent_path();
    const auto first = root / "first";
    const auto second = root / "second";
    std::filesystem::create_directory(first);
    std::filesystem::create_directory(second);
    const auto relative = "version: 1\ncontent:\n  textures: sources/images\n";
    const auto a = parse_project_descriptor(relative, first / "atlas.project.yaml");
    const auto b = parse_project_descriptor("version: 1", second / "atlas.project.yaml");
    EXPECT_EQ(a.source_root("texture"), a.root() / "sources/images");
    EXPECT_EQ(b.source_root("texture"), b.root() / "content/textures");
    const auto relocated = root / "relocated";
    std::filesystem::rename(first, relocated);
    const auto reopened = parse_project_descriptor(relative, relocated / "atlas.project.yaml");
    EXPECT_EQ(reopened.source_root("texture"), reopened.root() / "sources/images");
    EXPECT_EQ(reopened.source_root("texture").lexically_relative(reopened.root()),
              a.source_root("texture").lexically_relative(a.root()));
}

/// @brief Reject conflicting ownership and malformed descriptors before provisioning paths.
TEST(project_descriptor_test, RejectsInvalidSchemaAndConflictingOwnership)
{
    streaming::tests::temporary_assets files;
    const auto path = files.path().parent_path() / "atlas.project.yaml";
    for (const auto* source :
         {"version: [", "version: 1\n---\nversion: 1", "version: 2", "version: 1\nversion: 1",
          "version: 1\nunknown: true", "version: 1\ncontent: []",
          "version: 1\ncontent: {textures: ../images}",
          "version: 1\ncontent: {textures: C:/images}",
          "version: 1\ncontent: {textures: 'content\\images'}",
          "version: 1\ncontent: {textures: vendor/atlas/images}",
          "version: 1\ncontent: {textures: content/UI/nested}",
          "version: 1\npaths: {cache: content}", "version: 1\nengine: .git"})
    {
        SCOPED_TRACE(source);
        EXPECT_THROW((void)parse_project_descriptor(source, path), std::invalid_argument);
    }

    EXPECT_FALSE(std::filesystem::exists(path.parent_path() / "content"));
}

/// @brief Reject alternate Windows paths that could bypass source-root validation.
TEST(project_descriptor_test, RejectsPathsWithAlternateWindowsSyntax)
{
    streaming::tests::temporary_assets files;
    const auto root = std::filesystem::canonical(files.path().parent_path());
    for (const auto* path :
         {"../outside", "cache/.. /escape", "cache/config:stream", "cache/NUL.txt", "//host/share"})
    {
        SCOPED_TRACE(path);
        EXPECT_THROW((void)authorize_project_path(root, root / path), std::invalid_argument);
    }
}
} // namespace atlas::application::tests
