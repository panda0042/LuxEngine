set(_lux_layer_assets
    AsterRidge/source-manifest.json
    AsterRidge/ice-albedo.png AsterRidge/ice-normal.png AsterRidge/ice-roughness.png
    AsterRidge/snow-albedo.png AsterRidge/snow-normal.png AsterRidge/snow-roughness.png
    FrontierVegetation/License.txt FrontierVegetation/source-manifest.json
    FrontierVegetation/norway-spruce/model.fbx FrontierVegetation/norway-spruce/materials.txt
    FrontierVegetation/norway-spruce/albedo-0.png FrontierVegetation/norway-spruce/normal-0.png
    FrontierVegetation/norway-spruce/albedo-1.png FrontierVegetation/norway-spruce/normal-1.png
    FrontierVegetation/norway-spruce/albedo-2.png FrontierVegetation/norway-spruce/normal-2.png
    LakesideSunrise/License.txt LakesideSunrise/source-manifest.json
    LakesideSunrise/lakeside_sunrise_water.hdr
    TropicalRock/License.txt TropicalRock/source-manifest.json
    TropicalRock/albedo.jpg TropicalRock/normal.png TropicalRock/roughness.png
    TropicalCoast/License.txt TropicalCoast/source-manifest.json
    TropicalCoast/BeachSand/albedo.jpg TropicalCoast/BeachSand/normal.jpg
    TropicalCoast/BeachSand/roughness.jpg
    LakesideOcean/coastal-capillary.png
    TidalCove/rocky_ridge_puresky_4k.hdr TidalCove/License.txt TidalCove/source-manifest.json
    TidalCove/Daylight.cube TidalCove/Sunset.cube
    HaeundaeSky/kloofendal_48d_partly_cloudy_puresky_4k.hdr HaeundaeSky/License.txt HaeundaeSky/source-manifest.json
    LakesideOcean/wasteland_clouds_puresky_4k.hdr LakesideOcean/cinematic-sky.json
    TropicalCoast/Boulder01/boulder_01_2k.gltf TropicalCoast/Boulder01/boulder_01.bin
    TropicalCoast/Boulder01/textures/boulder_01_arm_2k.jpg
    TropicalCoast/Boulder01/textures/boulder_01_diff_2k.jpg
    TropicalCoast/Boulder01/textures/boulder_01_nor_gl_2k.jpg
    TropicalCoast/Rock07/rock_07_2k.gltf TropicalCoast/Rock07/rock_07.bin
    TropicalCoast/Rock07/textures/rock_07_arm_2k.jpg
    TropicalCoast/Rock07/textures/rock_07_diff_2k.jpg
    TropicalCoast/Rock07/textures/rock_07_nor_gl_2k.jpg
)
set(_lux_runtime_manifest "")
foreach(_lux_asset IN LISTS _lux_layer_assets)
    get_filename_component(_lux_directory "${_lux_asset}" DIRECTORY)
    install(FILES "${CMAKE_CURRENT_LIST_DIR}/Assets/${_lux_asset}"
        DESTINATION "bin/assets/${_lux_directory}" COMPONENT LuxSampleContent)
    string(APPEND _lux_runtime_manifest "assets/${_lux_asset}\n")
endforeach()

set(_lux_mere_scene "${CMAKE_SOURCE_DIR}/scenes/AstralMere/AstralMere.lux")
set(_lux_layer_scenes "${_lux_mere_scene}")
string(APPEND _lux_runtime_manifest "scenes/AstralMere.lux\n")
foreach(_scene IN ITEMS TidalCove TidalCoveGrains TidalCoveField TidalCoveOcean TidalCoveReef TidalCoveSunset)
    list(APPEND _lux_layer_scenes "${CMAKE_CURRENT_LIST_DIR}/TidalCove/${_scene}.lux")
    string(APPEND _lux_runtime_manifest "scenes/${_scene}.lux\n")
endforeach()
add_custom_command(TARGET LuxSampleAssets POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_lux_sample_assets_dir}/../scenes"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${_lux_layer_scenes} "${_lux_sample_assets_dir}/../scenes/"
    VERBATIM)
install(FILES ${_lux_layer_scenes} DESTINATION bin/scenes COMPONENT LuxSampleContent)
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/LuxSampleContent.txt" CONTENT "${_lux_runtime_manifest}")
