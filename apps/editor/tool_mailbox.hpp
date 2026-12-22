/** @file @brief Scoped authority for commands from authored editor tools. */
#pragma once
#include "panels.hpp"
#include <atlas/scripting/domain.hpp>
#include <utility>

namespace atlas::editor
{
/// @brief Publish only bounded value commands. Lua receives no file or UI pointers.
class tool_mailbox final : public scripting::synchronous_service
{
  public:
    explicit tool_mailbox(bool shell) : shell_{shell}
    {
    } ///< Only the installed shell can request lifecycle commands.

    /// @brief A denied command invalidates the entire current batch.
    scripting::service_result invoke(std::span<const mvvm::value> arguments) override
    {
        if (!accepting_)
        {
            return scripting::service_result::failure(scripting::service_error::unavailable);
        }

        if (commands_.size() == 32)
        {
            discard();
            return scripting::service_result::failure(scripting::service_error::capacity);
        }

        const auto* text =
            arguments.size() == 1 ? std::get_if<std::string>(&arguments.front()) : nullptr;
        if (!text)
        {
            discard();
            return scripting::service_result::failure(scripting::service_error::rejected);
        }

        const auto& command = *text;
        static constexpr std::array editing{
            std::pair{"add_child", control_kind::add_child},
            std::pair{"remove", control_kind::remove},
            std::pair{"narrower", control_kind::narrower}, std::pair{"wider", control_kind::wider},
            std::pair{"toggle_visible", control_kind::toggle_visible}};
        static constexpr std::array lifecycle{
            std::pair{"new", control_kind::new_document},
            std::pair{"save", control_kind::save},
            std::pair{"reopen", control_kind::reopen},
            std::pair{"undo", control_kind::undo},
            std::pair{"redo", control_kind::redo},
            std::pair{"next_document", control_kind::cycle_document},
            std::pair{"close_document", control_kind::close_document},
            std::pair{"recover", control_kind::recover_document}};
        for (const auto& [name, kind] : editing)
        {
            if (command == name)
            {
                commands_.push_back({kind, {}});
                return scripting::service_result::success();
            }
        }

        if (shell_)
        {
            for (const auto& [name, kind] : lifecycle)
            {
                if (command == name)
                {
                    commands_.push_back({kind, {}});
                    return scripting::service_result::success();
                }
            }
        }

        discard();
        return scripting::service_result::failure(scripting::service_error::rejected);
    }

    /// @brief Consume once after model and UI synchronization succeeded.
    std::vector<control_action> publish() noexcept
    {
        accepting_ = false;
        return std::exchange(commands_, {});
    }

  private:
    friend class tool_command_phase; ///< Only an owner phase can enable command ingress.

    /// @brief Abandoned phases never leave a command for a later input frame.
    void discard() noexcept
    {
        accepting_ = false;
        commands_.clear();
    }

    bool shell_;                           ///< Installed shell privilege.
    bool accepting_ = false;               ///< Enabled only during input dispatch.
    std::vector<control_action> commands_; ///< Unpublished actions of the current phase.
};

/// @brief Retain the service through cleanup even if the host retires a failed panel.
class tool_command_phase
{
  public:
    tool_command_phase(std::shared_ptr<tool_mailbox> mailbox, bool accepting) noexcept
        : mailbox_(std::move(mailbox))
    {
        mailbox_->discard();
        mailbox_->accepting_ = accepting;
    } ///< Open before the first callback.

    tool_command_phase(const tool_command_phase&) = delete;            ///< One cleanup owner.
    tool_command_phase& operator=(const tool_command_phase&) = delete; ///< Cannot replace a phase.
    tool_command_phase(tool_command_phase&&) noexcept =
        default; ///< Transfer cleanup to the router.

    ~tool_command_phase()
    {
        if (mailbox_)
        {
            mailbox_->discard();
        }
    } ///< Discard all unpublished actions on early return or unwind.

  private:
    std::shared_ptr<tool_mailbox> mailbox_; ///< Lives independently of the panel and its VM.
};
} // namespace atlas::editor
