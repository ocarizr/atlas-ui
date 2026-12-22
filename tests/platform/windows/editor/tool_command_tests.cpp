/** @file @brief Bounded editor service authority and scoped input publication. */
#include "tool_mailbox.hpp"
#include <algorithm>
#include <gtest/gtest.h>

namespace atlas::editor::tests
{
namespace
{
/// @brief Submit through the same native service used by a tool script.
scripting::service_result send(tool_mailbox& mailbox, std::string command)
{
    const std::array<mvvm::value, 1> arguments{std::move(command)};
    return mailbox.invoke(arguments);
}
} // namespace

/// @brief Simulate an early exit between a successful callback and panel completion.
TEST(tool_commands, abandoned_panels_close_together_and_cannot_replay)
{
    auto shell = std::make_shared<tool_mailbox>(true);
    auto project = std::make_shared<tool_mailbox>(false);
    {
        tool_command_phase first{shell, true};
        tool_command_phase second{project, true};
        ASSERT_TRUE(send(*shell, "save").has_value());
        ASSERT_TRUE(send(*project, "wider").has_value());
    }
    EXPECT_FALSE(send(*shell, "save").has_value());
    EXPECT_FALSE(send(*project, "wider").has_value());
    tool_command_phase next{project, true};
    EXPECT_TRUE(project->publish().empty());
    tool_command_phase idle{shell, false};
    EXPECT_FALSE(send(*shell, "save").has_value());
    EXPECT_TRUE(shell->publish().empty());
}

/// @brief A refused command disallows publication of an earlier command from this phase.
TEST(tool_commands, project_cannot_escalate_or_invent_commands)
{
    auto project = std::make_shared<tool_mailbox>(false);
    for (const auto* forbidden : {"save", "unknown"})
    {
        tool_command_phase phase{project, true};
        ASSERT_TRUE(send(*project, "wider").has_value());
        const auto rejected = send(*project, forbidden);
        ASSERT_NE(rejected.error_if(), nullptr);
        EXPECT_EQ(*rejected.error_if(), scripting::service_error::rejected);
        EXPECT_FALSE(send(*project, "remove").has_value());
        EXPECT_TRUE(project->publish().empty());
    }
}

/// @brief A real script may enqueue a command before failing elsewhere in the handler.
TEST(tool_commands, failed_lua_handler_cannot_leak_into_another_panel)
{
    auto service = std::make_shared<tool_mailbox>(false);
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"panel"}));
    scripting::domain runtime;
    runtime.bind_context("view", model);
    runtime.register_service({"editor.command", {mvvm::value_type::text}, {}, service});
    runtime.register_source({"commands", 1, "@commands.lua", R"(
        return {
            run=function(name,fail)
                native.call("editor.command", name)
                if fail then error("after enqueue") end
                return name,fail
            end,
            invalid=7
        }
    )"});
    const auto failing = runtime.create({"commands", "view"});
    const auto healthy = runtime.create({"commands", "view"});
    const auto invalid = runtime.create({"commands", "view"});
    model->begin_frame(1);
    runtime.begin_frame(1);
    const std::array<mvvm::value, 2> first{std::string{"wider"}, true};
    {
        tool_command_phase phase{service, true};
        const auto result = runtime.try_call(failing, "run", first);
        ASSERT_NE(result.error_if(), nullptr);
        EXPECT_EQ(result.error_if()->code, scripting::script_error::lua);
    }
    EXPECT_FALSE(send(*service, "wider").has_value());
    const auto absent = runtime.try_call(healthy, "missing");
    ASSERT_NE(absent.value_if(), nullptr);
    EXPECT_TRUE(absent.value_if()->empty());
    const auto wrong = runtime.try_call(invalid, "invalid");
    ASSERT_NE(wrong.error_if(), nullptr);
    EXPECT_EQ(wrong.error_if()->code, scripting::script_error::lua);
    tool_command_phase phase{service, true};
    const std::array<mvvm::value, 2> next{std::string{"narrower"}, false};
    const auto reply = runtime.try_call(healthy, "run", next);
    ASSERT_NE(reply.value_if(), nullptr);
    EXPECT_TRUE(std::ranges::equal(*reply.value_if(), next));
    const auto commands = service->publish();
    ASSERT_EQ(commands.size(), 1U);
    EXPECT_EQ(commands.front().kind, control_kind::narrower);
}

/// @brief Count the exact limit and its immediate neighbors.
class command_limit : public ::testing::TestWithParam<unsigned>
{
};

/// @brief A full mailbox never publishes a prefix of a larger batch.
TEST_P(command_limit, publishes_only_complete_bounded_phases)
{
    auto project = std::make_shared<tool_mailbox>(false);
    tool_command_phase phase{project, true};
    for (unsigned i = 0; i < GetParam(); ++i)
    {
        const auto result = send(*project, "wider");
        if (i < 32)
        {
            ASSERT_TRUE(result.has_value());
        }
        else
        {
            ASSERT_NE(result.error_if(), nullptr);
            EXPECT_EQ(*result.error_if(), scripting::service_error::capacity);
        }
    }

    EXPECT_EQ(project->publish().size(), GetParam() <= 32 ? GetParam() : 0U);
    EXPECT_FALSE(send(*project, "wider").has_value());
}

INSTANTIATE_TEST_SUITE_P(boundaries, command_limit, ::testing::Values(31U, 32U, 33U));
} // namespace atlas::editor::tests
