/** @file @brief Compare model ingestion and separate binding storage from frame churn. */
#include "../consumer_support/probe_resource.hpp"
#include "sample.hpp"
#include <atlas/mvvm_content/document.hpp>
#include <atlas/mvvm_content/prepared.hpp>
#include <atlas/ui_mvvm/binding_session.hpp>

namespace atlas::behavior
{
/// @brief Both transports must produce the same usable field set.
bool ingest(const mvvm::definition& source)
{
    const auto count = source.fields.size();
    const auto xml = mvvm_content::try_write_xml(source);
    auto binary = mvvm_content::try_encode_prepared(source);
    if (!xml.value_if() || !binary.value_if())
    {
        return false;
    }

    sample parse, decode;
    {
        parse.start();
        const auto document = mvvm_content::try_parse_xml(*xml.value_if());
        if (!document.value_if())
        {
            return false;
        }

        const auto schema = mvvm::try_compile(*document.value_if());
        if (!parse.finish("xml_compile", count, {768 + 368 * count}) || !schema.value_if())
        {
            return false;
        }

        decode.start();
        const auto prepared = mvvm_content::try_decode_prepared(*binary.value_if());
        if (!decode.finish("avmp", count, {640 + 352 * count}) || !prepared.value_if())
        {
            return false;
        }

        for (const auto& field : source.fields)
        {
            if (!schema.value_if()->find_field(field.name) ||
                !prepared.value_if()->find_field(field.name))
            {
                return false;
            }
        }
    }
    binary.value_if()->pop_back();
    return !mvvm_content::try_decode_prepared(*binary.value_if()).has_value() && parse.balanced() &&
           decode.balanced();
}

/// @brief Names exceed the small-string capacity.
mvvm::definition make_source(std::size_t count)
{
    mvvm::definition source{"hud"};
    for (std::size_t i = 0; i < count; ++i)
    {
        source.fields.push_back({"normalized_opacity_" + std::to_string(i), 0.75});
    }

    return source;
}

/// @brief Subscribe up to capacity and reject a distinct extra target.
bool connect(ui_mvvm::binding_session& bindings, const mvvm::definition& source,
             const std::vector<ui::element_handle>& targets,
             std::vector<ui_mvvm::binding_handle>& handles, sample& bind)
{
    const auto count = source.fields.size();
    for (std::size_t i = 0; i < count; ++i)
    {
        auto token = bindings.bind(targets[i], {source.fields[i].name, ui::property::opacity,
                                                ui_mvvm::binding_mode::two_way});
        if (!token.sequence)
        {
            return false;
        }

        handles.push_back(token);
    }

    if (!bind.finish("bindings", count, {448, 4 + count}) ||
        bindings.bind(targets.back(), {source.fields.front().name, ui::property::opacity}).sequence)
    {
        return false;
    }

    return true;
}

/// @brief Activate distinct subscriptions, apply a dirty batch and retire before the model.
bool exercise(std::size_t count)
{
    const auto source = make_source(count);
    if (!ingest(source))
    {
        return false;
    }

    const auto schema = mvvm::compile(source);
    auto storage = std::make_shared<benchmarks::probe_resource>();
    auto adapter = std::make_shared<benchmarks::probe_resource>();
    sample create, bind, dirty, clean;
    {
        create.start();
        auto model = std::make_shared<mvvm::view_model>(schema, mvvm::runtime_limits{}, storage);
        if (!create.finish("model", count, {896}))
        {
            return false;
        }

        ui::element_tree tree;
        std::vector<ui::element_handle> targets;
        std::vector<ui_mvvm::binding_handle> handles;
        handles.reserve(count);
        for (std::size_t i = 0; i <= count; ++i)
        {
            targets.push_back(tree.create());
        }

        {
            bind.start();
            ui_mvvm::binding_session bindings{tree, model, 41, {count}, adapter};
            if (!connect(bindings, source, targets, handles, bind))
            {
                return false;
            }

            tree.commands().begin_frame(1);
            bindings.publish();
            tree.apply(tree.commands().seal());
            model->begin_frame(1);
            const auto model_calls = storage->calls.load();
            const auto adapter_calls = adapter->calls.load();
            dirty.start();
            for (auto token : handles)
            {
                if (!bindings.write_back(token, 0.5F))
                {
                    return false;
                }
            }

            if (!model->flush())
            {
                return false;
            }

            tree.commands().begin_frame(2);
            bindings.publish();
            if (!dirty.finish("dirty", count, {0}) || tree.commands().pending() != count)
            {
                return false;
            }

            tree.apply(tree.commands().seal());
            tree.commands().begin_frame(3);
            clean.start();
            bindings.publish();
            if (!clean.finish("clean", count, {0}) || tree.commands().pending() ||
                storage->calls != model_calls || adapter->calls != adapter_calls)
            {
                return false;
            }

            tree.apply(tree.commands().seal());
            for (std::size_t i = 0; i < count; ++i)
            {
                if (tree.requested(targets[i]).opacity != 0.5F)
                {
                    return false;
                }
            }
        }
        model->begin_frame(2);
        if (adapter->live || !model->set(schema.field(source.fields.front().name), 0.25) ||
            !model->flush() || model->inspect().callbacks)
        {
            return false;
        }
    }
    std::cout << "pmr_model_binding_peaks," << count << ',' << storage->peak << ',' << adapter->peak
              << '\n';
    return presentation::within_budget("model_pmr", storage->peak, 80000 + 48 * count) &&
           presentation::within_budget("binding_pmr", adapter->peak, 208 * count) &&
           !storage->live && create.balanced() && bind.balanced() && dirty.balanced() &&
           clean.balanced();
}
} // namespace atlas::behavior

/// @brief Check both workload sizes in one process.
int main()
{
    return atlas::behavior::exercise(16) && atlas::behavior::exercise(128) ? 0 : 1;
}
