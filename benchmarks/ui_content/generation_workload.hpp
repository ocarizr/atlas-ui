/** @file @brief Comparable native generated and explicit nested-cell workloads. */
#pragma once
#include "../ui/layout_probe.hpp"
#include <atlas/mvvm/view_model.hpp>
#include <atlas/ui/paint_engine.hpp>
#include <atlas/ui/subtree_transaction.hpp>
#include <atlas/ui_content/item_generation.hpp>

namespace atlas::ui_content::benchmarks
{
void run_virtual_generation(const jobs::job_dispatcher& workers,
                            bool smoke);                     ///< Exact virtual cases.
inline constexpr ui::layout_rect viewport{0, 0, 1920, 1080}; ///< Common logical render bounds.
inline constexpr std::size_t admitted_maximum =
    256; ///< Record limit represented by the largest measured case.
/// @brief Deterministic source mutations shared by both construction policies.
enum class change
{
    fields,     ///< Change every item width.
    reorder,    ///< Move the first retained identity to the last position.
    replacement ///< Retire every identity and reinsert the same application keys.
};

/// @brief Exercise identical input lifecycle callbacks in both trees.
class cell_handler final : public ui::input_handler
{
    /// @brief Input preparation has no application side effects in this workload.
    ui::event_response on_event(const ui::routed_event&, ui::command_buffer&) override
    {
        return {};
    }
};

/// @brief Build reproducible unequal widths with stable nonzero application keys.
inline mvvm::schema make_schema(std::size_t count)
{
    mvvm::definition definition{"entries", {}, {}, {}, {{"records", {{"width", 1.0}}, {}}}};
    for (std::size_t i = 0; i < count; ++i)
    {
        definition.collections.front().items.push_back(
            {i + 1, {12.0 + static_cast<double>(i % 17)}});
    }

    return mvvm::compile(definition);
}

/// @brief Use ordinary layout metadata for both generated and explicit cells.
inline void style_cell(ui::element_tree& tree, ui::element_handle root, double width)
{
    auto style = tree.layout(root);
    style.intrinsic = {static_cast<float>(width), 8};
    tree.set_layout(root, style);
}

/// @brief Create the same three-node nested template for both policies.
inline void create_cell(ui::element_tree& tree, ui::element_handle root)
{
    const auto nested = tree.create(root);
    const auto leaf = tree.create(nested);
    tree.set_panel(root, ui::overlay_layout{});
    tree.set_panel(nested, ui::overlay_layout{});
    tree.set_panel(leaf, ui::leaf_layout{});
    auto paint = tree.paint(leaf);
    paint.fill = true;
    tree.set_paint(leaf, paint);
}

/// @brief Own an independent source, UI tree and measured allocation resource.
class workload
{
  public:
    /// @brief Keep startup outside frame timing and reserve old/new coexistence capacity.
    workload(const jobs::job_dispatcher& workers, std::size_t count, bool generated)
        : memory{std::make_shared<ui::benchmarks::probe_resource>()}, schema{make_schema(count)},
          collection{schema.collection("records")}, field{schema.item_field(collection, "width")},
          model{std::make_shared<mvvm::view_model>(
              schema, mvvm::runtime_limits{.max_commands = 2048, .max_arguments = 4096}, memory)},
          tree{{.max_elements = 1 + 2 * 3 * admitted_maximum}, memory},
          input{tree,
                {.max_nodes = 1 + 2 * 3 * admitted_maximum,
                 .max_bindings = 1 + 2 * 3 * admitted_maximum},
                memory},
          layout{workers, {}, memory}, paint{workers, {}, memory}, generated_{generated}
    {
        root = tree.create();
        tree.set_panel(root, ui::vertical_layout{});
        if (generated_)
        {
            session = std::make_unique<generation_session>(
                tree, input,
                generation_limits{
                    .max_hosts = 1, .max_cells = admitted_maximum, .max_nodes_per_cell = 3},
                memory);
            host = session->add(root, model, collection,
                                {.create =
                                     [](entry_context& context)
                                 {
                                     create_cell(context.tree(), context.root());
                                     context.bind(context.root(), std::make_shared<cell_handler>(),
                                                  {true, true, true});
                                 },
                                 .refresh =
                                     [this](entry_context& context)
                                 {
                                     style_cell(context.tree(), context.root(),
                                                context.source().number(*context.item(), field));
                                 }});
            session->synchronize();
        }
        else
        {
            update_explicit();
        }

        prepare(1);
    }

    /// @brief Include source edit construction and flush before UI publication.
    void update_source(std::uint64_t frame, change kind)
    {
        model->begin_frame(frame);
        const auto source = model->capture(collection);
        std::vector<mvvm::collection_edit> edits;
        if (kind == change::fields)
        {
            for (std::size_t i = 0; i < source.size(); ++i)
            {
                edits.push_back(mvvm::collection_edit::set(
                    source.item(i), field, 12.0 + static_cast<double>((i + frame) % 17)));
            }
        }
        else if (kind == change::reorder && source.size() > 1)
        {
            edits.push_back(mvvm::collection_edit::move(source.item(0), source.size() - 1));
        }
        else if (kind == change::replacement)
        {
            for (std::size_t i = 0; i < source.size(); ++i)
            {
                edits.push_back(mvvm::collection_edit::remove(source.item(i)));
            }

            for (std::size_t i = 0; i < source.size(); ++i)
            {
                edits.push_back(mvvm::collection_edit::insert(
                    i, {i + 1, {12.0 + static_cast<double>((i + frame) % 17)}}));
            }
        }

        if (!edits.empty())
        {
            model->submit(collection, edits);
        }

        model->flush();
        if (session)
        {
            session->synchronize();
        }
        else if (!edits.empty())
        {
            update_explicit();
        }
    }

    /// @brief Retain explicit keyed nodes and publish the same bounded subtree transaction.
    void update_explicit()
    {
        const auto source = model->capture(collection);
        ui::subtree_transaction transaction{tree, input};
        std::vector<std::pair<mvvm::item_handle, ui::element_handle>> next;
        std::vector<ui::element_handle> ordered;
        for (const auto& old : explicit_)
        {
            bool retained = false;
            for (std::size_t i = 0; i < source.size(); ++i)
            {
                retained |= source.item(i) == old.first;
            }

            if (!retained)
            {
                transaction.retire(old.second);
                transaction.tree().remove(transaction.staged(old.second));
            }
        }

        for (std::size_t i = 0; i < source.size(); ++i)
        {
            const auto found = std::ranges::find(explicit_, source.item(i),
                                                 &decltype(explicit_)::value_type::first);
            auto target = found == explicit_.end()
                              ? transaction.tree().create(transaction.staged(root))
                              : transaction.staged(found->second);
            if (found == explicit_.end())
            {
                create_cell(transaction.tree(), target);
                transaction.bind(target, std::make_shared<cell_handler>(), {true, true, true});
            }

            style_cell(transaction.tree(), target, source.number(source.item(i), field));
            ordered.push_back(target);
            next.emplace_back(source.item(i), transaction.published(target));
        }

        transaction.order_children(transaction.staged(root), ordered);
        transaction.commit();
        explicit_ = std::move(next);
    }

    /// @brief Complete layout, paint, capture, input preparation and lifecycle cleanup.
    void prepare(std::uint64_t frame)
    {
        geometry = layout.update(tree, viewport);
        packet = paint.calculate(tree.snapshot(), geometry);
        input.begin_frame(frame, tree.snapshot(), geometry);
        input.process({});
        input.tick();
        input.late_tick();
        input.end_frame();
        tree.apply(tree.commands().seal());
    }

    /// @brief Return logical sibling order independently from physical slot allocation.
    std::vector<ui::element_handle> cells() const
    {
        std::vector<ui::element_handle> result;
        if (session)
        {
            for (const auto& entry : session->entries(host))
            {
                result.push_back(entry.root);
            }
        }
        else
        {
            for (const auto& entry : explicit_)
            {
                result.push_back(entry.second);
            }
        }

        return result;
    }

    std::shared_ptr<ui::benchmarks::probe_resource>
        memory;          ///< Requested-byte census; excludes unrelated and vendor heaps.
    mvvm::schema schema; ///< Immutable typed layout shared by this source.
    mvvm::collection_handle collection;          ///< Resolved source collection.
    mvvm::item_field_handle field;               ///< Resolved numeric width field.
    std::shared_ptr<mvvm::view_model> model;     ///< Independent observable source owner.
    ui::element_tree tree;                       ///< Live owner hierarchy.
    ui::input_session input;                     ///< Input lifecycle and geometry preparation.
    ui::layout_engine layout;                    ///< Existing layout coordinator.
    ui::paint_engine paint;                      ///< Existing CPU painter coordinator.
    ui::layout_snapshot geometry;                ///< Last completed layout packet.
    ui::paint_snapshot packet;                   ///< Last completed paint packet.
    ui::element_handle root;                     ///< Authored vertical stack host.
    std::unique_ptr<generation_session> session; ///< Present only for generated policy.
    std::size_t host = 0;                        ///< Generator registration identity.

  private:
    bool generated_; ///< Construction policy selected at setup.
    std::vector<std::pair<mvvm::item_handle, ui::element_handle>>
        explicit_; ///< Keyed explicit cell identities retained across updates.
};
} // namespace atlas::ui_content::benchmarks
