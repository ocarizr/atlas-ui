/** @file @brief Build-local widget, schema, material and script acquisition for generated entries.
 */
#pragma once
#include "generation_runtime.hpp"
#include "material_sources.hpp"
#include <set>

namespace atlas::ui_content::detail
{
/// @brief All storage access finishes before generated entry factories can run.
class generation_compiler
{
  public:
    generation_compiler(const document& source, const construction& options,
                        const model_map& models,
                        std::shared_ptr<generation_control> control); ///< Stage exact sources.
    std::shared_ptr<compiled_entry>
    compile(const element& host, const generation_definition& generation,
            const mvvm::schema& schema,
            mvvm::collection_handle collection); ///< Resolve one host's item layout.
    std::shared_ptr<compiled_entry>
    compile_placement(const element& host,
                      assets::asset_ref widget); ///< Compile a direct widget without item bindings.
    std::map<assets::asset_ref, streaming::read_stamp> dependencies; ///< Typed exact input stamps.
    material_sources materials; ///< Shared material/shader resolution within this build.
  private:
    bool valid_{}; ///< All source descriptors and revisions admitted.
    std::shared_ptr<compiled_entry>
    compile_source(const element& host,
                   assets::asset_ref source); ///< Resolve common entry admission.
    const mvvm::schema*
    model_schema(assets::asset_ref source); ///< Resolve/cache immutable schema only.
    /// @brief Resolve and verify factories for all model contexts.
    bool prepare_models(compiled_entry& output, const document& source);
    bool prepare(compiled_entry& output,
                 const document& source); ///< Resolve models, textures and scripts.
    const document& source_;              ///< Parent authoring retained only during compilation.
    const construction& options_;         ///< Bootstrap-only storage and prepared tables.
    std::shared_ptr<generation_control> control_;   ///< Shared owner lifetime and admission.
    std::map<assets::asset_ref, document> widgets_; ///< Distinct owned widget documents.
    std::map<assets::asset_ref, mvvm::schema>
        schemas_; ///< Deduplicated immutable local model layouts.
    std::map<std::string, std::size_t, std::less<>>
        depths_; ///< Parent host ancestry for route admission.
    std::set<assets::asset_id>
        registered_; ///< Script sources already present in the shared domain.
};
} // namespace atlas::ui_content::detail
