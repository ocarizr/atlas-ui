cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/fixture.cmake")

# Change only the Lua bytes. The revision, size, XML and ViewModel stay identical.
set(script "${space}:0000000000000003")
set(source "${project}/content/scripts/ui/gain.lua")
set(view_xml "<ui version='1'><model name='hud' asset='${model}'/><element id='home'><behavior model='hud' asset='${script}'/></element></ui>")
set(model_xml "<ViewModel version='1' name='hud'><Fields><Field name='xp' type='integer' value='7'/></Fields></ViewModel>")
set(lua "local xp = model.field('xp') return {tick=function() model.add_integer(xp, 1) end}")
string(LENGTH "${view_xml}" view_size)
string(LENGTH "${model_xml}" model_size)
string(LENGTH "${lua}" script_size)
file(MAKE_DIRECTORY "${project}/content/ui" "${project}/content/view_models" "${project}/content/scripts/ui")
file(WRITE "${project}/atlas.project.yaml" "version: 1\n")
file(WRITE "${project}/content/ui/home.xml" "${view_xml}")
file(WRITE "${project}/content/view_models/hud.xml" "${model_xml}")
file(WRITE "${source}" "${lua}")
set(importer "revision='1' importer='raw' importer-version='1' settings-version='1'")
file(WRITE "${project}/atlas.catalog.xml"
    "<asset-catalog version='1' namespace='${space}' next-local='4'>"
    "<asset id='${view}' type='ui' root='ui' path='home.xml' byte-size='${view_size}' ${importer}>"
    "<dependency id='${model}' type='view_model'/><dependency id='${script}' type='script'/></asset>"
    "<asset id='${model}' type='view_model' root='view_model' path='hud.xml' byte-size='${model_size}' ${importer}/>"
    "<asset id='${script}' type='script' root='script' path='gain.lua' byte-size='${script_size}' ${importer}/>"
    "</asset-catalog>")

set(cook_args --project "${project}/atlas.project.yaml" --root ui "${view}")
set(cache "${work}/cooked")
file(MAKE_DIRECTORY "${cache}" "${work}/packages")
run(0 "${cook}" ${cook_args} --incremental --output "${cache}/seed")
string(REPLACE "xp, 1" "xp, 4" edited "${lua}")
file(WRITE "${source}" "${edited}")
run(0 "${cook}" ${cook_args} --previous "${cache}/seed" --output "${cache}/incremental")
if(NOT command_output MATCHES "Reused 1 of 3 cooked assets")
    fail_scenario("Only the unchanged model should be reused. ${command_output}")
endif()
run(0 "${cook}" ${cook_args} --output "${cache}/full")

# No stale script may be taken from the prior generation after the source disappears.
file(REMOVE "${source}")
run(1 "${cook}" ${cook_args} --previous "${cache}/incremental" --output "${cache}/missing")
require_absent("${cache}/missing")
file(GLOB abandoned "${cache}/.atlas_stage_*")
if(abandoned)
    fail_scenario("Missing source left staged output")
endif()

file(REMOVE_RECURSE "${project}")
foreach(generation IN ITEMS seed incremental full)
    run(0 "${package}" --input "${cache}/${generation}" --output "${work}/packages/${generation}" --profile plain)
endforeach()
file(REMOVE_RECURSE "${cache}")
set(root "${work}/relocated content")
file(RENAME "${work}/packages" "${root}")

function(expect_tick generation expected)
    run(0 "${verify}" --tick "${root}/${generation}" "${view}")
    string(STRIP "${command_output}" observed)
    if(NOT observed STREQUAL "xp 7 -> ${expected}")
        fail_scenario("${generation} tick produced '${observed}' instead of xp 7 -> ${expected}")
    endif()
endfunction()

expect_tick(seed 8)
expect_tick(incremental 11)
expect_tick(full 11)

# Neither failure may publish a frame or expose even a partial catalog.
function(expect_rejected generation diagnostic)
    run(1 "${verify}" --tick "${root}/${generation}" "${view}")
    if(NOT command_output STREQUAL "" OR NOT command_error MATCHES "${diagnostic}")
        fail_scenario("Expected ${diagnostic}, got ${command_error} ${command_output}")
    endif()
endfunction()

string(REPEAT "!" 512 corrupt)
file(WRITE "${root}/seed/manifest.atlas" "${corrupt}")
expect_rejected(seed "Invalid bundle signature")
file(REMOVE "${root}/full/bundle_1.bin")
expect_rejected(full "Invalid bundle mount or member")
expect_tick(incremental 11)
file(REMOVE_RECURSE "${work}")
