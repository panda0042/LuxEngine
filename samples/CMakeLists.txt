# Independent executables demonstrating the engine as a framework.
if(CMAKE_CONFIGURATION_TYPES)
    set(_lux_sample_assets_dir "${CMAKE_BINARY_DIR}/bin/$<CONFIG>/assets")
else()
    set(_lux_sample_assets_dir "${CMAKE_BINARY_DIR}/bin/assets")
endif()
add_custom_target(LuxSampleAssets ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/Assets" "${_lux_sample_assets_dir}"
    VERBATIM)
include(RuntimeContent.cmake)
function(lux_add_sample target)
    cmake_parse_arguments(PARSE_ARGV 1 sample "NO_CLI" "" "")
    add_executable(${target} ${sample_UNPARSED_ARGUMENTS})
    target_link_libraries(${target} PRIVATE LuxSampleSupport)
    lux_set_target_warnings(${target})
    lux_copy_runtime(${target})
    add_dependencies(${target} LuxSampleAssets)
    set_target_properties(${target} PROPERTIES
        VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:${target}>")
    if(LUX_BUILD_TESTS AND NOT sample_NO_CLI)
        add_test(NAME ${target}_smoke COMMAND ${target} --smoke-test)
        set_tests_properties(${target}_smoke PROPERTIES TIMEOUT 60 LABELS "gpu;sample"
            WORKING_DIRECTORY "$<TARGET_FILE_DIR:${target}>"
            ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;LUX_VULKAN_VALIDATION=sync")
        add_test(NAME ${target}_help COMMAND ${target} --help)
        set_tests_properties(${target}_help PROPERTIES TIMEOUT 10 LABELS "headless;sample")
    endif()
endfunction()

add_subdirectory(Common)
add_subdirectory(CargoYard)
add_subdirectory(AsterRidge)
add_subdirectory(LakesideOcean)
add_subdirectory(Haeundae)
add_subdirectory(TidalCove)
add_subdirectory(FrontierCounty)
add_library(LuxAstralMereLayer OBJECT
    "../scenes/AstralMere/SceneLayer.cpp"
    "AsterRidge/Landscape.cpp")
target_include_directories(LuxAstralMereLayer PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(LuxAstralMereLayer PRIVATE LuxEngine::Runtime)
lux_set_target_warnings(LuxAstralMereLayer)
function(lux_link_astral_mere target)
    target_link_libraries(${target} PRIVATE LuxAstralMereLayer)
    add_dependencies(${target} LuxSampleAssets)
endfunction()
if(TARGET LuxPlayer)
    lux_link_astral_mere(LuxPlayer)
endif()
set_property(DIRECTORY ${CMAKE_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT SampleAsterRidge)

if(LUX_BUILD_TESTS)
    find_package(Python3 3.8 REQUIRED COMPONENTS Interpreter)
    add_test(NAME Samples_installed_layer_content
        COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/Tests/VerifyInstalledLayerContent.py"
            "${CMAKE_COMMAND}" "${CMAKE_BINARY_DIR}" "$<TARGET_FILE_DIR:LuxPlayer>" "$<CONFIG>")
    set_tests_properties(Samples_installed_layer_content PROPERTIES
        LABELS "headless;sample;assets" TIMEOUT 60)
    add_test(NAME FrontierCounty_asset_integrity COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tools/PrepareRainyCreekAssets.py" --verify)
    add_test(NAME FrontierCounty_asset_tool COMMAND "${Python3_EXECUTABLE}" -m unittest discover
        -s "${CMAKE_SOURCE_DIR}/tools/Tests" -p test_rainy_creek_assets.py)
    set_tests_properties(FrontierCounty_asset_integrity FrontierCounty_asset_tool PROPERTIES
        LABELS "headless;sample;assets" TIMEOUT 60)
    add_test(NAME Samples_cc0_assets COMMAND ${CMAKE_COMMAND}
        "-DASSET_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/Assets" -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/VerifyAssets.cmake")
    set_tests_properties(Samples_cc0_assets PROPERTIES LABELS "headless;sample" TIMEOUT 30)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_executable(LuxSampleCaptureTests Tests/CaptureWriteTest.cpp)
        target_link_libraries(LuxSampleCaptureTests PRIVATE LuxSampleSupport)
        lux_set_target_warnings(LuxSampleCaptureTests)
        lux_copy_runtime(LuxSampleCaptureTests)
        add_dependencies(LuxSampleCaptureTests LuxSampleAssets)
        add_test(NAME Samples_capture_write_failure COMMAND LuxSampleCaptureTests)
        set_tests_properties(Samples_capture_write_failure PROPERTIES
            LABELS "gpu;sample" TIMEOUT 60 SKIP_RETURN_CODE 77
            ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;LUX_VULKAN_VALIDATION=sync")
    endif()
    add_executable(LuxSampleUtf8Tests Tests/Utf8Test.cpp)
    target_link_libraries(LuxSampleUtf8Tests PRIVATE LuxSampleSupport)
    target_include_directories(LuxSampleUtf8Tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    lux_set_target_warnings(LuxSampleUtf8Tests)
    lux_copy_runtime(LuxSampleUtf8Tests)
    add_test(NAME Samples_utf8 COMMAND LuxSampleUtf8Tests)
    set_tests_properties(Samples_utf8 PROPERTIES LABELS "headless;sample" TIMEOUT 10)
    add_executable(LuxEntryPointTests Tests/EntryPointTest.cpp)
    target_link_libraries(LuxEntryPointTests PRIVATE LuxEngine::Engine)
    lux_set_target_warnings(LuxEntryPointTests)
    lux_copy_runtime(LuxEntryPointTests)
    add_test(NAME Core_entry_point COMMAND LuxEntryPointTests)
    set_tests_properties(Core_entry_point PROPERTIES LABELS "headless;sample" TIMEOUT 10)
endif()
