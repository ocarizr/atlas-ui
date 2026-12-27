/** @file @brief Bounded virtual realization with exact geometry and requested-memory census. */
#include "../jobs/allocation_counter.hpp"
#include "generation_workload.hpp"
#include <chrono>
#include <cmath>
#include <iostream>

namespace atlas::ui_content::benchmarks
{
namespace
{
/// @brief Large source admission remains independent from the fixed physical tree budget.
mvvm::schema virtual_schema(std::size_t count)
{
    mvvm::definition source{"entries", {}, {}, {}, {{"records", {{"height", 20.0}}, {}}}};
    for (std::size_t i = 0; i < count; ++i)
    {
        source.collections[0].items.push_back({i + 1, {20.0 + static_cast<double>(i % 7)}});
    }

    return mvvm::compile(source, {.max_collection_items = 65536});
}

/// @brief Time full owner preparation and require metadata-only source records offscreen.
class virtual_workload
{
  public:
    virtual_workload(const jobs::job_dispatcher& workers, std::size_t count, bool variable)
        : schema{virtual_schema(count)}, collection{schema.collection("records")},
          field{schema.item_field(collection, "height")},
          model{std::make_shared<mvvm::view_model>(schema, mvvm::runtime_limits{}, memory)},
          tree{{.max_elements = 256}, memory},
          input{tree, {.max_nodes = 256, .max_bindings = 256}, memory},
          session{tree, input, {.max_cells = 48, .max_nodes_per_cell = 3}, memory},
          layout{workers, {}, memory}, painter{workers, {}, memory}
    {
        root = tree.create();
        tree.set_panel(root, ui::scroll_layout{});
        generation_policy policy;
        policy.virtualization = variable ? generation_virtualization{.height_field = "height"}
                                         : generation_virtualization{.height = 20};
        host =
            session.add(root, model, collection,
                        {.create =
                             [](entry_context& context)
                         {
                             create_cell(context.tree(), context.root());
                         },
                         .refresh =
                             [this, variable](entry_context& context)
                         {
                             const auto height = context.source().number(*context.item(), field);
                             if (!height)
                             {
                                 context.reject();
                                 return;
                             }

                             auto style = context.tree().layout(context.root());
                             style.intrinsic = {40, variable ? static_cast<float>(*height) : 20.f};
                             context.tree().set_layout(context.root(), style);
                         }},
                        policy);
        ready = host != generation_session::invalid_host &&
                session.set_viewport(host, {.height = 400}) && session.synchronize();
    } ///< Setup includes schema, source capture, geometry indexing and initial realization.

    bool ready{}; ///< Refuse frames after a rejected setup.

    bool prepare(std::uint64_t frame)
    {
        if (!model->begin_frame(frame))
        {
            return false;
        }

        const auto source = model->capture(collection);
        if (source.size() && frame % 5 == 0)
        {
            const std::array edit{mvvm::collection_edit::set(
                source.item(0), field, 20.0 + static_cast<double>(frame % 7))};
            if (!model->submit(collection, edit))
            {
                return false;
            }
        }

        if (source.size() > 1 && frame % 7 == 0)
        {
            const std::array edit{mvvm::collection_edit::move(source.item(0), source.size() - 1)};
            if (!model->submit(collection, edit))
            {
                return false;
            }
        }

        if (!model->flush())
        {
            return false;
        }

        auto scroll = std::get<ui::scroll_layout>(tree.panel(root));
        scroll.offset.y =
            static_cast<float>((frame * 173) % std::max(std::size_t{1}, source.size() * 20));
        tree.set_panel(root, scroll);
        if (!session.synchronize())
        {
            return false;
        }

        geometry = layout.update(tree, {0, 0, 100, 400});
        const auto snapshot = tree.snapshot();
        packet = painter.calculate(snapshot, geometry);
        if (!geometry.status() || !packet.status() || !input.begin_frame(frame, snapshot, geometry))
        {
            return false;
        }

        session.restore_focus();
        if (!input.process({}))
        {
            return false;
        }

        if (!input.tick())
        {
            return false;
        }

        if (!input.late_tick())
        {
            return false;
        }

        if (!input.end_frame())
        {
            return false;
        }

        return static_cast<bool>(tree.apply(tree.commands().seal()));
    } ///< Include source flush, publication, capture, layout, paint and input preparation.

    bool check(bool variable) const
    {
        const auto source = model->capture(collection);
        const auto stats = session.statistics(host);
        float offset = 0;
        for (std::size_t i = 0; i < source.size(); ++i)
        {
            const auto extent = source.number(source.item(i), field);
            if (!extent)
            {
                return false;
            }

            const auto height = variable ? static_cast<float>(*extent) : 20.f;
            if (i >= stats.first && i - stats.first < stats.realized)
            {
                const auto item = geometry.find(session.entries(host)[i - stats.first].root);
                if (!item || item->bounds.y != offset || item->bounds.height != height)
                {
                    std::cerr << "virtual generation exact geometry mismatch: index=" +
                                     std::to_string(i) + " expected_y=" + std::to_string(offset) +
                                     " actual_y=" + std::to_string(item ? item->bounds.y : -1) +
                                     " expected_height=" + std::to_string(height) +
                                     " actual_height=" +
                                     std::to_string(item ? item->bounds.height : -1)
                              << "\n";
                    return false;
                }
            }

            offset += height;
        }

        if (stats.logical != source.size() || stats.extent != offset || stats.realized > 25 ||
            tree.size() != 2 + stats.realized * 4)
        {
            std::cerr << "virtual generation logical/physical budget mismatch" << "\n";
            return false;
        }

        return true;
    } ///< Independent serial prefix reference includes every source extent without widgets.

    std::shared_ptr<ui::benchmarks::probe_resource> memory =
        std::make_shared<ui::benchmarks::probe_resource>(); ///< Shared census.
    mvvm::schema schema;                                    ///< Immutable source metadata.
    mvvm::collection_handle collection;                     ///< Typed source route.
    mvvm::item_field_handle field;                          ///< Exact per-record height.
    std::shared_ptr<mvvm::view_model> model;                ///< Mutable data owned on coordinator.
    ui::element_tree tree;                                  ///< Fixed physical admission.
    ui::input_session input;      ///< Bounded live plus retiring handlers.
    generation_session session;   ///< Destroy before borrowed owners.
    ui::layout_engine layout;     ///< Shared dispatcher, no private threads.
    ui::paint_engine painter;     ///< Ordinary paint pipeline.
    ui::layout_snapshot geometry; ///< Current immutable result.
    ui::paint_snapshot packet;    ///< Current immutable quads.
    ui::element_handle root{};    ///< Vertical viewport.
    std::size_t host = 0;         ///< Native source host.
};

/// @brief Report percentiles as observations, with no unstable timing acceptance threshold.
double virtual_percentile(std::vector<double> values, double fraction)
{
    std::ranges::sort(values);
    return values[static_cast<std::size_t>(
                      std::ceil(fraction * static_cast<double>(values.size()))) -
                  1];
}

/// @brief Separate setup from warmed scroll/source updates and check complete PMR teardown.
bool run_virtual(const jobs::job_dispatcher& workers, std::size_t count, bool variable, bool smoke)
{
    std::shared_ptr<ui::benchmarks::probe_resource> memory;
    {
        const auto begin = std::chrono::steady_clock::now();
        virtual_workload value{workers, count, variable};
        const auto setup =
            std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - begin)
                .count();
        memory = value.memory;
        memory->reset();
        std::vector<double> times;
        jobs::workloads::allocation_counts allocations{};
        const auto samples = smoke ? 2U : 100U;
        for (std::uint64_t frame = 1; frame <= samples + 5; ++frame)
        {
            jobs::workloads::begin_allocation_counting();
            const auto start = std::chrono::steady_clock::now();
            const bool prepared = value.ready && value.prepare(frame);
            const auto elapsed =
                std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start)
                    .count();
            const auto census = jobs::workloads::end_allocation_counting();
            if (!prepared || !value.check(variable))
            {
                return false;
            }

            if (frame > 5)
            {
                times.push_back(elapsed);
                allocations.calls += census.calls;
                allocations.requested_bytes += census.requested_bytes;
            }
        }

        const auto stats = value.session.statistics(value.host);
        std::cout << "{\"mode\":\"virtual\",\"variable\":" << variable << ",\"records\":" << count
                  << ",\"samples\":" << samples << ",\"realized\":" << stats.realized
                  << ",\"live_nodes\":" << value.tree.size() << ",\"setup_us\":" << setup
                  << ",\"p50_us\":" << virtual_percentile(times, .5)
                  << ",\"p95_us\":" << virtual_percentile(times, .95)
                  << ",\"p99_us\":" << virtual_percentile(times, .99)
                  << ",\"pmr_live_bytes\":" << memory->live.load()
                  << ",\"pmr_peak_bytes\":" << memory->peak.load()
                  << ",\"cpp_allocation_calls\":" << allocations.calls
                  << ",\"cpp_requested_bytes\":" << allocations.requested_bytes << "}\n";
    }
    if (memory->live.load())
    {
        std::cerr << "virtual generation retained PMR bytes after teardown" << "\n";
        return false;
    }

    return true;
}
} // namespace

/// @brief Exercise zero, small, large and maximum admitted logical sources with bounded widgets.
bool run_virtual_generation(const jobs::job_dispatcher& workers, bool smoke)
{
    for (const auto count : {std::size_t{0}, std::size_t{5}, std::size_t{10}, std::size_t{1000},
                             std::size_t{4096}, std::size_t{65536}})
    {
        for (const auto variable : {false, true})
        {
            if (!run_virtual(workers, count, variable, smoke))
            {
                return false;
            }
        }
    }

    return true;
}
} // namespace atlas::ui_content::benchmarks
