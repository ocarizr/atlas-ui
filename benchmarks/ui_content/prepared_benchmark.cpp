/** @file @brief Compare XML and prepared construction from equivalent in-memory assets. */
#include "fixture_validation.hpp"
#include <algorithm>
#include <atlas/ui_content/prepared.hpp>
#include <chrono>
#include <cstdio>
#include <iostream>

namespace atlas::ui_content
{
namespace
{
/// @brief Reuse one UI asset across distinct menus to isolate the graph and contract costs.
flow_document menu_graph(assets::asset_ref source)
{
    flow_document graph;
    graph.regions.push_back({"main", "menu_0", ""});
    for (std::size_t index = 0; index < 32; ++index)
    {
        const auto name = "menu_" + std::to_string(index);
        graph.screens.push_back({name, "main", source});
        if (index != 0)
        {
            graph.transitions.push_back({.id = "go_" + std::to_string(index),
                                         .from = graph.screens.at(index - 1).id,
                                         .to = name,
                                         .operation = flow_operation::replace});
        }
    }

    return graph;
}

/// @brief Keep the comparison reproducible and outside filesystem and GPU timing.
class benchmark
{
    /// @brief Build one shared shape template and an authored menu of bounded size.
    benchmark_status prepare(std::size_t elements)
    {
        assets::catalog_document data{assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23")};
        material_template shape{};
        shape.defaults.kind = ui::material_kind::shape;
        shape.defaults.radius = {0.25F, 0.25F, 0.25F, 0.25F};
        const auto material =
            add(data, "material.xml", assets::asset_type::material, write_material_xml(shape));
        document document_value;
        document_value.elements.resize(elements);
        document_value.elements.front().id = "root";
        for (std::size_t i = 1; i < elements; ++i)
        {
            auto& node = document_value.elements.at(i);
            node.id = "panel_" + std::to_string(i);
            node.parent = "root";
            node.paint.fill = true;
            node.material = material;
        }

        if (auto valid = fixture_links("menu.xml", check_document_links(document_value));
            !valid.has_value())
        {
            return valid;
        }

        xml_ = write_xml(document_value);
        const auto source = add(data, "menu.xml", assets::asset_type::ui, xml_);
        const auto graph = menu_graph(source);
        if (auto valid = fixture_links("flow.xml", check_flow_links(graph)); !valid.has_value())
        {
            return valid;
        }

        flow_xml_ = write_flow_xml(graph);
        const auto flow_source = add(data, "flow.xml", assets::asset_type::flow, flow_xml_);
        mount_ = std::make_unique<streaming::catalog_streamer>(
            jobs_, assets::catalog::compile(std::move(data)), std::move(storage_));
        auto view = prepare_view(source, {*mount_});
        auto flow = prepare_flow(flow_source, {*mount_});
        auto menu = view ? try_encode_prepared(*view) : std::nullopt;
        auto graph_bytes = flow ? try_encode_prepared(*flow) : std::nullopt;
        if (!menu || !graph_bytes)
        {
            return benchmark_status::failure(std::string{"Could not prepare benchmark inputs"});
        }

        prepared_ = std::move(*menu);
        flow_prepared_ = std::move(*graph_bytes);
        return benchmark_status::success();
    }

    /// @brief Reject changed content before emitting any timing or constructing a Flow manager.
    benchmark_status check_parity(const construction& options) const
    {
        const auto decoded_menu = try_decode_prepared(prepared_);
        if (!decoded_menu)
        {
            return benchmark_status::failure(std::string{"Invalid prepared benchmark view"});
        }

        const auto& menu = *decoded_menu;
        if (auto valid = fixture_links("prepared menu", check_document_links(menu.view));
            !valid.has_value())
        {
            return valid;
        }

        const auto authored = parse_xml({xml_});
        if (!authored || write_xml(menu.view) != write_xml(*authored))
        {
            return benchmark_status::failure(std::string{"Prepared menu differs from menu.xml"});
        }

        const auto original = instance::build(*authored, options);
        const auto cooked = build_prepared(menu, options);
        if (!original || !cooked ||
            original->tree().material(original->find("panel_1")) !=
                cooked->tree().material(cooked->find("panel_1")))
        {
            return benchmark_status::failure(
                std::string{"Prepared menu material differs at panel_1"});
        }

        const auto decoded_flow = try_decode_prepared_flow(flow_prepared_);
        if (!decoded_flow)
        {
            return benchmark_status::failure(std::string{"Invalid prepared benchmark flow"});
        }

        const auto& flow = *decoded_flow;
        if (auto valid = fixture_links("prepared Flow", check_flow_links(flow.graph));
            !valid.has_value())
        {
            return valid;
        }

        const auto parsed_flow = parse_flow_xml({flow_xml_});
        if (!parsed_flow || write_flow_xml(flow.graph) != write_flow_xml(*parsed_flow))
        {
            return benchmark_status::failure(std::string{"Prepared graph differs from flow.xml"});
        }

        return benchmark_status::success();
    }

  public:
    /// @brief Verify semantic output and report decode plus construction separately.
    benchmark_status run(bool smoke)
    {
        const std::size_t elements = smoke ? 16U : 512U;
        const std::size_t samples = smoke ? 1U : 40U;
        if (auto ready = prepare(elements); !ready.has_value())
        {
            return ready;
        }

        const construction options{*mount_};
        if (auto parity = check_parity(options); !parity.has_value())
        {
            return parity;
        }

        const auto read_xml = [&]
        {
            return parse_xml({xml_});
        };
        const auto read_prepared = [&]
        {
            return try_decode_prepared(prepared_);
        };
        const auto from_xml = [&]
        {
            const auto decoded = read_xml();
            return decoded ? instance::build(*decoded, options) : nullptr;
        };
        const auto from_prepared = [&]
        {
            auto decoded = read_prepared();
            return decoded ? build_prepared(*decoded, options) : nullptr;
        };
        std::cout << "xml_bytes=" << xml_.size() << " prepared_bytes=" << prepared_.size() << '\n';
        if (!measure("xml_decode", read_xml, samples) ||
            !measure("prepared_decode", read_prepared, samples) ||
            !measure("xml_decode_and_build", from_xml, samples) ||
            !measure("prepared_decode_and_build", from_prepared, samples) ||
            !run_flow(options, samples))
        {
            return benchmark_status::failure(std::string{"Benchmark sample failed"});
        }

        return benchmark_status::success();
    }

  private:
    /// @brief Compare equally validated graph decodes and manager construction before screen I/O.
    bool run_flow(const construction& options, std::size_t samples) const
    {
        const auto authored = [&]
        {
            return parse_flow_xml({flow_xml_});
        };
        const auto prepared = [&]
        {
            return try_decode_prepared_flow(flow_prepared_);
        };
        const auto authored_manager = [&]
        {
            auto decoded = authored();
            return decoded ? std::make_unique<flow_manager>(std::move(*decoded),
                                                            make_flow_loader(options))
                           : nullptr;
        };
        const auto prepared_manager = [&]
        {
            auto decoded = prepared();
            return decoded ? build_prepared_flow(*decoded, options) : nullptr;
        };
        std::cout << "flow_xml_bytes=" << flow_xml_.size()
                  << " flow_prepared_bytes=" << flow_prepared_.size() << '\n';
        return measure("flow_xml_decode", authored, samples) &&
               measure("flow_prepared_decode", prepared, samples) &&
               measure("flow_xml_decode_and_build", authored_manager, samples) &&
               measure("flow_prepared_decode_and_build", prepared_manager, samples);
    }

    /// @brief Compare identical material/view IDs across the two construction paths.
    assets::asset_ref add(assets::catalog_document& data, const char* name, assets::asset_type type,
                          const std::string& bytes)
    {
        const assets::asset_ref source{assets::allocate_id(data), type};
        data.records.push_back({source, {"benchmark", name}, 1, bytes.size()});
        storage_.sources.emplace(
            name, streaming::memory_asset{
                      std::make_shared<const streaming::asset_bytes>(bytes.begin(), bytes.end())});
        storage_.routes.push_back({source, 1, name, 0});
        return source;
    }

    /// @brief Decode and construction can refuse a sample before statistics are published.
    template <class Sample> static bool valid_sample(const Sample& value)
    {
        return static_cast<bool>(value);
    }

    /// @brief Measure only admitted iterations and stop immediately on rejection.
    template <class Run>
    static bool measure(std::string_view name, const Run& run, std::size_t count)
    {
        for (int warmup = 0; warmup < 3; ++warmup)
        {
            if (!valid_sample(run()))
            {
                return false;
            }
        }

        using clock = std::chrono::steady_clock; ///< Monotonic interval measurement.
        std::vector<double> samples;
        samples.reserve(count);
        for (std::size_t i = 0; i < count; ++i)
        {
            const auto start = clock::now();
            const auto result = run();
            samples.push_back(
                std::chrono::duration<double, std::micro>(clock::now() - start).count());
            if (!valid_sample(result))
            {
                return false;
            }
        }

        std::ranges::sort(samples);
        std::cout << name << " p50_us=" << samples.at(count / 2)
                  << " p95_us=" << samples.at((count - 1) * 95 / 100) << '\n';
        return std::cout.good();
    }

    jobs::job_system jobs_{2};         ///< Shared workers for authorized in-memory material access.
    streaming::storage_mount storage_; ///< Candidate raw catalog mount.
    std::unique_ptr<streaming::catalog_streamer> mount_; ///< Typed source for both paths.
    std::string xml_;                                    ///< Authored UI source bytes.
    std::vector<std::byte> prepared_;                    ///< Equivalent typed binary bytes.
    std::string flow_xml_;                 ///< Authored graph used for the Flow comparison.
    std::vector<std::byte> flow_prepared_; ///< Graph and exact revisions under test.
};
} // namespace
} // namespace atlas::ui_content

/// @brief Run the smoke-sized or measured deterministic scenario.
int main(int argc, char** argv)
{
    const bool smoke = argc == 2 && std::string_view{argv[1]} == "--smoke";
    atlas::ui_content::benchmark probe;
    const auto status = probe.run(smoke);
    if (const auto* error = status.error_if())
    {
        std::cerr << *error << '\n';
        return 1;
    }

    return 0;
}
