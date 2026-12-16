# The Flow depends on the view, which depends on the ViewModel. A second view is independent.
set(independent "${space}:0000000000000004")
set(independent_xml "<ui version='1'><element id='independent'/></ui>")
string(LENGTH "${independent_xml}" independent_size)
file(WRITE "${project}/content/ui/independent.xml" "${independent_xml}")
set(independent_entry "<asset id='${independent}' type='ui' root='ui' path='independent.xml' revision='1' byte-size='${independent_size}' importer='raw' importer-version='1' settings-version='1'/>")

function(write_incremental_catalog model_record)
    file(WRITE "${project}/atlas.catalog.xml"
        "<asset-catalog version='1' namespace='${space}' next-local='5'>${view_entry}${edge}${product}</asset>${model_record}${flow_entry}${independent_entry}</asset-catalog>")
endfunction()

function(expect_reuse expected)
    if(NOT command_output MATCHES "Reused ${expected} of 4 cooked assets")
        file(REMOVE_RECURSE "${work}")
        message(FATAL_ERROR "Unexpected incremental cook result: ${command_output}")
    endif()
endfunction()

set(incremental_args ${cook_args} --root ui "${independent}")
set(seed "${work}/cache_seed")
write_incremental_catalog("${model_entry}")
run(0 "${cook}" ${incremental_args} --incremental --output "${seed}")
expect_reuse(0)
run(0 "${cook}" ${incremental_args} --previous "${seed}" --output "${seed}")
expect_reuse(4)

# Capture a same-length edit without advancing the authored revision or importer.
string(REPLACE "value='7'" "value='8'" changed_model_xml "${model_xml}")
file(WRITE "${project}/content/view_models/hud.xml" "${changed_model_xml}")
run(0 "${cook}" ${incremental_args} --previous "${seed}" --output "${work}/cache_edit")
expect_reuse(1)
run(0 "${cook}" ${incremental_args} --incremental --output "${work}/cache_edit")
expect_reuse(0)

string(REPLACE "settings-version='1'" "settings-version='2'" changed_model_entry "${model_entry}")
write_incremental_catalog("${changed_model_entry}")
run(0 "${cook}" ${incremental_args} --previous "${work}/cache_edit" --output "${work}/cache_settings")
expect_reuse(1)

# A damaged entry is recompiled without evicting valid sibling results.
file(APPEND "${work}/cache_settings/0000000000000004.asset" "damaged")
run(0 "${cook}" ${incremental_args} --previous "${work}/cache_settings" --output "${work}/cache_repaired")
expect_reuse(3)
run(0 "${cook}" ${incremental_args} --incremental --output "${work}/cache_repaired")
run(0 "${package}" --input "${work}/cache_repaired" --output "${work}/cache_packed" --profile plain)
run(0 "${verify}" "${project}/atlas.project.yaml" "${work}/cache_packed" "${view}" "${flow}")

# A prior generation without the optional index produces a full cook.
run(0 "${cook}" ${incremental_args} --previous "${work}/cooked_flow" --output "${work}/cache_legacy")
expect_reuse(0)

# Even with a cache, invalid authored XML fails before publishing a generation.
string(REPLACE "version='1'" "version='9'" bad_model_xml "${changed_model_xml}")
file(WRITE "${project}/content/view_models/hud.xml" "${bad_model_xml}")
run(1 "${cook}" ${incremental_args} --previous "${work}/cache_repaired" --output "${work}/cache_invalid")
require_absent("${work}/cache_invalid")

file(WRITE "${project}/content/view_models/hud.xml" "${model_xml}")
write_catalog("${view_entry}${edge}${product}</asset>${model_entry}${flow_entry}")
