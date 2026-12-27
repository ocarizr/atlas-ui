/** @file @brief Developer fixture host for debugging the actual embedded Lua C++ interpreter. */
#include "transport.hpp"
#include <atlas/scripting/domain.hpp>
#include <charconv>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>

namespace
{
#if ATLAS_NATIVE_LUA_DEBUG_HOST
/// @brief Read developer fixtures, never application assets or packaged project content.
std::optional<std::string> read_fixture(const std::filesystem::path& path)
{
    std::ifstream file{path, std::ios::binary};
    if (!file)
    {
        std::cerr << "Cannot read Lua developer fixture: " << path << '\n';
        return std::nullopt;
    }

    std::string bytes(524289, '\0');
    file.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    bytes.resize(static_cast<std::size_t>(file.gcount()));
    if (bytes.size() > 524288 || file.bad())
    {
        std::cerr << "Lua developer fixture exceeds 512 KiB or read failed\n";
        return std::nullopt;
    }

    return bytes;
}

/// @brief Execute a fixture with a distinct local value so the debugger can identify its target.
bool tick(atlas::scripting::domain& owner, atlas::scripting::instance_handle instance,
          std::int64_t seed)
{
    const atlas::mvvm::value argument{seed};
    return owner.try_call(instance, "tick", {&argument, 1}).has_value();
}

/// @brief Exercise separate domain lifetimes and two instances in the shared UI interpreter.
bool run_domains(std::string_view target, const atlas::scripting::source_asset& source,
                 atlas::scripting::debugger_options options)
{
    if (target != "ui" && target != "application")
    {
        std::cerr << "Debugger domain must be ui or application\n";
        return false;
    }

    const auto schema = atlas::mvvm::compile({"debug_fixture"});
    auto ui_model = std::make_shared<atlas::mvvm::view_model>(schema);
    auto app_model = std::make_shared<atlas::mvvm::view_model>(schema);
    atlas::scripting::domain ui;
    atlas::scripting::domain application;
    for (auto* owner : {&ui, &application})
    {
        if (!owner->try_register_source(source).has_value() ||
            !owner
                 ->try_register_source(
                     {"entry", 1, "=atlas-debug-host", "return require('fixture')"})
                 .has_value())
        {
            return false;
        }
    }

    ui.bind_context("view", ui_model);
    application.bind_context("state", app_model);
    const auto menu = ui.try_create({"entry", "view"});
    const auto sibling = ui.try_create({"entry", "view"});
    const auto app = application.try_create({"entry", "state"});
    if (!menu.has_value() || !sibling.has_value() || !app.has_value())
    {
        return false;
    }

    const auto target_ui = target == "ui";
    auto& selected = target_ui ? ui : application;
    const auto instance = target_ui ? *menu.value_if() : *app.value_if();
    if (!selected.attach_debugger(instance, std::move(options)).has_value())
    {
        return false;
    }

    ui_model->begin_frame(1);
    app_model->begin_frame(1);
    ui.begin_frame(1);
    application.begin_frame(1);

    // Both untargeted instances execute the same catalog module while the debugger is attached.
    if (!tick(ui, *sibling.value_if(), 101))
    {
        return false;
    }

    std::cout << "Completed UI sibling tick\n";
    if (!(target_ui ? tick(application, *app.value_if(), 71) : tick(ui, *menu.value_if(), 41)))
    {
        return false;
    }

    std::cout << (target_ui ? "Completed application peer tick\n" : "Completed UI peer tick\n");
    if (!tick(selected, instance, target_ui ? 41 : 71) ||
        !selected.detach_debugger(instance).has_value())
    {
        return false;
    }

    std::cout << "Completed " << target << " domain tick\n";
    return true;
}

/// @brief Reject partial numeric arguments and fixture names outside the scripting catalog limits.
bool run_fixture(int argc, char** argv)
{
    if (argc != 4 && argc != 5)
    {
        std::cerr
            << "Usage: atlas_lua_debug_host <script.lua> <LuaPanda.lua> <port> [ui|application]\n";
        return false;
    }

    std::uint16_t port = 0;
    const auto* end = argv[3] + std::strlen(argv[3]);
    const auto parsed = std::from_chars(argv[3], end, port);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !port)
    {
        std::cerr << "Debugger port must be 1..65535\n";
        return false;
    }

    std::error_code error;
    const auto path = std::filesystem::absolute(argv[1], error);
    if (error)
    {
        return false;
    }

    const auto source = "@" + path.lexically_normal().generic_string();
    auto agent = read_fixture(argv[2]);
    auto script = read_fixture(path);
    if (!agent || !script)
    {
        return false;
    }

    atlas::scripting::debugger_options options{
        std::move(*agent), atlas::scripting::development::make_loopback_transport(), port};
    if (argc == 5)
    {
        return run_domains(argv[4], {"fixture", 1, source, std::move(*script)}, std::move(options));
    }

    auto model = std::make_shared<atlas::mvvm::view_model>(atlas::mvvm::compile({"debug_fixture"}));
    atlas::scripting::session behavior{model};
    if (!behavior.try_load(*script, source).has_value() ||
        !behavior.attach_debugger(std::move(options)).has_value())
    {
        return false;
    }

    model->begin_frame(1);
    behavior.begin_frame(1);
    const auto result = behavior.try_call("tick");
    if (const auto* failure = result.error_if())
    {
        std::cerr << failure->message() << '\n';
        return false;
    }

    if (!behavior.detach_debugger().has_value())
    {
        return false;
    }

    std::cout << "Completed owner-thread tick\n";
    return true;
}
#endif
} // namespace

/// @brief Run one deterministic owner-thread tick; a debugger pause advances no simulation time.
int main(int argc, char** argv)
{
    if (argc == 2 && std::string_view{argv[1]} == "--version")
    {
        std::cout << "Atlas Lua development host / embedded Lua 5.5.1 C++\n";
        return 0;
    }

    if (!atlas::scripting::session::debugger_available())
    {
        std::cerr
            << "Configure with ATLAS_ENABLE_LUA_DEBUGGER=ON; never enable in shipping builds.\n";
        return 1;
    }

#if ATLAS_NATIVE_LUA_DEBUG_HOST
    if (!run_fixture(argc, argv))
    {
        std::cerr << "Cannot run fixture. Check the script and loopback debugger listener.\n";
        return 1;
    }

    return 0;
#else
    std::cerr << "The Lua developer socket adapter requires Windows integration.\n";
    return 1;
#endif
}
