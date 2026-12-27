/**
 * @file
 * @brief Versioned prepared UI and material descriptors.
 */
#pragma once
#include <atlas/ui_content/flow.hpp>
#include <optional>

namespace atlas::ui_content
{
/// @brief Exact authored revision required in the runtime catalog.
struct prepared_dependency
{
    assets::asset_ref source;                                    ///< Stable typed identity.
    std::uint64_t revision = 0;                                  ///< Positive authored revision.
    bool operator==(const prepared_dependency&) const = default; ///< Exact revision match.
};

/// @brief Owned material descriptor included in a prepared view.
struct prepared_material_record
{
    assets::asset_ref source; ///< Material identity also present in the dependency table.
    material_document value;  ///< Validated template or sparse override.
};

/// @brief Immutable ViewModel schema whose identity and revision remain catalog-backed.
struct prepared_model_record
{
    assets::asset_ref source;          ///< Shared source for any number of named model contexts.
    std::optional<mvvm::schema> value; ///< Validated schema owning fields and signal protocols.
};

/// @brief One reusable widget document; transitive schemas/materials are deduplicated by the view.
struct prepared_widget_record
{
    assets::asset_ref source; ///< Exact typed widget asset in the dependency closure.
    document value;           ///< Typed entry subtree and item contract.
};

/// @brief Typed intermediate representation independent of XML and backing storage.
struct prepared_view
{
    assets::asset_ref source;                        ///< Original UI asset identity.
    document view;                                   ///< Ordered view authoring data.
    std::vector<prepared_dependency> dependencies;   ///< Sorted closure including the view itself.
    std::vector<prepared_material_record> materials; ///< Sorted transitive material descriptors.
    std::vector<prepared_model_record> models;       ///< Sorted unique ViewModel definitions.
    std::vector<prepared_widget_record> widgets{};   ///< Sorted unique widget entry descriptors.
};

/// @brief Prepare the current XML UI revision and its material closure from a catalog mount.
[[nodiscard]] std::optional<prepared_view> prepare_view(assets::asset_ref source,
                                                        const construction& options);
/// @brief Return no record when the prepared view or its envelope is rejected.
[[nodiscard]] std::optional<std::vector<std::byte>>
try_encode_prepared(const prepared_view& source);
/// @brief Return no view for a bad envelope or incomplete archive.
[[nodiscard]] std::optional<prepared_view> try_decode_prepared(std::span<const std::byte> bytes);
/// @brief Read a prepared UI record through the current storage mount.
[[nodiscard]] std::optional<prepared_view> load_prepared(assets::asset_ref source,
                                                         const construction& options);
/// @brief Check mounted revisions and construct a private runtime instance.
[[nodiscard]] std::unique_ptr<instance> build_prepared(const prepared_view& source,
                                                       const construction& options);

/// @brief Dependency contract for one distinct separately prepared screen.
struct prepared_flow_screen
{
    assets::asset_ref source;                      ///< Stable UI asset identity.
    std::vector<prepared_dependency> dependencies; ///< Exact closure of its prepared UI record.
};

/// @brief Prepared Flow graph and catalog bindings, independent of physical storage.
struct prepared_flow
{
    prepared_dependency source; ///< Original Flow asset identity and revision.
    flow_document graph;        ///< Validated authoring graph used by the normal runtime.
    std::vector<prepared_flow_screen> screens; ///< Sorted distinct UI dependency contracts.
};

/// @brief Read the authored graph and prepare the exact dependency contract for every screen.
[[nodiscard]] std::optional<prepared_flow> prepare_flow(assets::asset_ref source,
                                                        const construction& options);
/// @brief Collect the sorted unique Flow, screen and transitive dependency revisions.
[[nodiscard]] std::optional<std::vector<prepared_dependency>>
flow_dependencies(const prepared_flow& source);
/// @brief Return no record when the prepared flow or its envelope is rejected.
[[nodiscard]] std::optional<std::vector<std::byte>>
try_encode_prepared(const prepared_flow& source);
/// @brief Reject incompatible, damaged or inconsistent Flow records.
[[nodiscard]] std::optional<prepared_flow>
try_decode_prepared_flow(std::span<const std::byte> bytes);
/// @brief Read and verify a typed binary Flow asset and its mounted dependency revisions.
[[nodiscard]] std::optional<prepared_flow> load_prepared_flow(assets::asset_ref source,
                                                              const construction& options);
/// @brief Construct the normal Flow Manager with nonblocking prepared screen reads.
[[nodiscard]] std::unique_ptr<flow_manager> build_prepared_flow(const prepared_flow& source,
                                                                const construction& options);
} // namespace atlas::ui_content
