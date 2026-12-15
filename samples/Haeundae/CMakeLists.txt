add_library(LuxHaeundaeWorld STATIC Coast.cpp Landscape.cpp Geometry.cpp Skyline.cpp)
target_link_libraries(LuxHaeundaeWorld PUBLIC LuxEngine::Engine)
lux_set_target_warnings(LuxHaeundaeWorld)
lux_add_sample(SampleHaeundae Main.cpp)
target_link_libraries(SampleHaeundae PRIVATE LuxHaeundaeWorld)
add_executable(LuxHaeundaeExport EXCLUDE_FROM_ALL Export.cpp)
target_link_libraries(LuxHaeundaeExport PRIVATE LuxHaeundaeWorld LuxEngine::Runtime)
lux_set_target_warnings(LuxHaeundaeExport)
lux_copy_runtime(LuxHaeundaeExport)

function(lux_link_haeundae target)
    target_sources(${target} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/SceneLayer.cpp")
    target_link_libraries(${target} PRIVATE LuxHaeundaeWorld)
    add_dependencies(${target} LuxSampleAssets)
endfunction()
if(TARGET LuxPlayer)
    lux_link_haeundae(LuxPlayer)
endif()

if(LUX_BUILD_TESTS)
    add_executable(LuxHaeundaeTests CoastTest.cpp Coast.cpp)
    target_link_libraries(LuxHaeundaeTests PRIVATE LuxEngine::Engine)
    lux_set_target_warnings(LuxHaeundaeTests)
    lux_copy_runtime(LuxHaeundaeTests)
    add_test(NAME SampleHaeundae_coast COMMAND LuxHaeundaeTests)
    set_tests_properties(SampleHaeundae_coast PROPERTIES TIMEOUT 30 LABELS "headless;sample;physics")
    add_test(NAME SampleHaeundae_invalid COMMAND SampleHaeundae --view invalid --frames 2)
    set_tests_properties(SampleHaeundae_invalid PROPERTIES WILL_FAIL TRUE TIMEOUT 10 LABELS "headless;sample")
    add_test(NAME SampleHaeundae_time COMMAND SampleHaeundae --time 2.07 --help)
    add_test(NAME SampleHaeundae_invalid_time COMMAND SampleHaeundae --time 2.07s --help)
    add_test(NAME SampleHaeundae_time_limit COMMAND SampleHaeundae --time 3600.01 --help)
    set_tests_properties(SampleHaeundae_time SampleHaeundae_invalid_time SampleHaeundae_time_limit
        PROPERTIES TIMEOUT 10 LABELS "headless;sample")
    set_tests_properties(SampleHaeundae_invalid_time SampleHaeundae_time_limit PROPERTIES WILL_FAIL TRUE)
    add_test(NAME SampleHaeundae_sand COMMAND SampleHaeundae --view sand --size 960x540 --frames 8)
    add_test(NAME SampleHaeundae_surf COMMAND SampleHaeundae --view surf --size 960x540 --aa taa --frames 12 --sound)
    add_test(NAME SampleHaeundae_invalid_sky COMMAND SampleHaeundae
        --overcast --sunset --frames 1)
    set_tests_properties(SampleHaeundae_invalid_sky PROPERTIES WILL_FAIL TRUE
        TIMEOUT 10 LABELS "headless;sample")
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME SampleHaeundae_capture
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/CheckRefraction.py"
                --test "$<TARGET_FILE:SampleHaeundae>")
        set_tests_properties(SampleHaeundae_capture PROPERTIES TIMEOUT 300 LABELS "gpu;sample"
            WORKING_DIRECTORY "$<TARGET_FILE_DIR:SampleHaeundae>"
            ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;LUX_VULKAN_VALIDATION=sync")
    endif()
    set_tests_properties(SampleHaeundae_smoke SampleHaeundae_sand SampleHaeundae_surf
        PROPERTIES TIMEOUT 240 LABELS "gpu;sample"
        WORKING_DIRECTORY "$<TARGET_FILE_DIR:SampleHaeundae>"
        ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;LUX_VULKAN_VALIDATION=sync")
endif()
