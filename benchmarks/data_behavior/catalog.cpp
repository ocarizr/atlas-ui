/** @file @brief Caller scratch versus owned translation snapshots and reload candidates. */
#include "sample.hpp"
#include <atlas/localization/context.hpp>

namespace atlas::localization
{
/// @brief Two complete locales with non-inline message bodies.
definition make_table(std::size_t count)
{
    definition source;
    source.fallback = "en";
    for (const std::string tag : {"en", "pt"})
    {
        language table;
        table.tag = tag;
        for (std::size_t i = 0; i < count; ++i)
        {
            message entry;
            entry.key = "key" + std::to_string(i);
            entry.text = tag + " translated label " + std::to_string(i);
            table.messages.push_back(std::move(entry));
        }

        source.languages.push_back(std::move(table));
    }

    return source;
}

/// @brief Reuse exactly one caller slot per fallback key, including on late failure.
bool validate(const definition& source, std::size_t count)
{
    auto slots = std::vector<validation_slot>(count);
    auto invalid = source;
    invalid.languages.back().messages.back().key = "missing";
    behavior::sample check;
    check.start();
    const auto short_buffer = validate_catalog(source, std::span{slots}.first(count - 1));
    const auto valid = validate_catalog(source, slots);
    const auto unknown = validate_catalog(invalid, slots);
    return check.finish("validation", count, {0}) && check.balanced() && valid.has_value() &&
           short_buffer.error_if() &&
           short_buffer.error_if()->code == catalog_errc::insufficient_space &&
           short_buffer.error_if()->required_slots == count && unknown.error_if() &&
           unknown.error_if()->code == catalog_errc::unknown_key;
}

/// @brief Compare argument construction with a pre-cancelled reload.
bool cancel_reload(context& source, const definition& table, behavior::sample& cancel,
                   behavior::sample& transfer)
{
    const auto count = table.languages.front().messages.size();
    std::stop_source stop;
    stop.request_stop();
    cancel.start();
    const auto stopped = source.reload(table, stop.get_token());
    if (!cancel.finish("cancel_copy", count, {864 * count}) || !stopped.error_if() ||
        stopped.error_if()->code != catalog_errc::cancelled)
    {
        return false;
    }

    auto candidate = table;
    transfer.start();
    const auto moved = source.reload(std::move(candidate), stop.get_token());
    // Moving the by-value argument can allocate iterator proxies in the checked STL.
    if (!transfer.finish("cancel_move", count, {0, 0, 64}) || !moved.error_if() ||
        moved.error_if()->code != catalog_errc::cancelled)
    {
        return false;
    }

    return true;
}

/// @brief Change one key consistently in both locales to isolate schema rejection.
bool reject_schema(context& source, const definition& table, behavior::sample& reject)
{
    const auto count = table.languages.front().messages.size();
    auto changed = table;
    for (auto& locale : changed.languages)
    {
        locale.messages.back().key = "different";
    }

    reject.start();
    const auto invalid = source.reload(std::move(changed));
    const bool within_limit = reject.finish("schema_change", count, {384 + 64 * count});
    return within_limit && invalid.error_if() &&
           invalid.error_if()->code == catalog_errc::schema_changed;
}

/// @brief Invalid and cancelled candidates cannot advance a revision or notify subscribers.
bool publish(std::size_t count)
{
    behavior::sample parse, create, cancel, transfer, reject, reload;
    {
        // The moved-from vector can retain a new iterator proxy until destruction.
        auto table = make_table(count);
        if (!validate(table, count))
        {
            return false;
        }

        const auto xml = write_xml(table);
        if (!xml.value_if())
        {
            return false;
        }

        parse.start();
        auto parsed = parse_xml(*xml.value_if());
        if (!parse.finish("catalog_xml", count, {2048 + 1200 * count}) || !parsed.value_if())
        {
            return false;
        }

        create.start();
        auto created = context::create(std::move(*parsed.value_if()));
        if (!create.finish("context", count, {768 + 80 * count}) || !created.value_if())
        {
            return false;
        }

        auto& source = **created.value_if();
        const auto key = source.key("key0");
        std::size_t calls = 0;
        auto token = source.observe(
            [&](std::uint64_t) noexcept
            {
                ++calls;
                return true;
            });
        if (!key.value_if() || !token.value_if() || !source.select("pt").has_value())
        {
            return false;
        }

        const auto before = source.resolve(*key.value_if());
        if (!before.value_if() || calls != 1)
        {
            return false;
        }

        if (!cancel_reload(source, table, cancel, transfer))
        {
            return false;
        }

        if (!reject_schema(source, table, reject))
        {
            return false;
        }

        const auto current = source.resolve(*key.value_if());
        if (calls != 1 || !current.value_if() ||
            current.value_if()->revision != before.value_if()->revision)
        {
            return false;
        }

        table.languages.back().messages.front().text = "reloaded translation";
        reload.start();
        const auto updated = source.reload(std::move(table));
        if (!reload.finish("reload", count, {448 + 80 * count}) || !updated.has_value() ||
            calls != 2)
        {
            return false;
        }

        const auto after = source.resolve(*key.value_if());
        const auto stats = source.publication_stats();
        if (!stats.value_if() || !after.value_if() ||
            after.value_if()->text != "reloaded translation" ||
            after.value_if()->revision != before.value_if()->revision + 1)
        {
            return false;
        }

        std::cout << "index_calls_bytes_scratch," << count << ',' << stats.value_if()->calls << ','
                  << stats.value_if()->requested_bytes << ',' << sizeof(validation_slot) * count
                  << '\n';
        created.value_if()->reset();
        if (before.value_if()->text != "pt translated label 0")
        {
            return false;
        }
    }
    return parse.balanced() && create.balanced() && cancel.balanced() && transfer.balanced() &&
           reject.balanced() && reload.balanced();
}
} // namespace atlas::localization

/// @brief Check both workload sizes in one process.
int main()
{
    return atlas::localization::publish(16) && atlas::localization::publish(128) ? 0 : 1;
}
