add_library(LuxCoveWorld STATIC Simulation.cpp World.cpp Grains.cpp Cove.hpp)
target_link_libraries(LuxCoveWorld PUBLIC LuxEngine::Engine)
lux_set_target_warnings(LuxCoveWorld)
lux_add_sample(SampleTidalCove Main.cpp)
target_link_libraries(SampleTidalCove PRIVATE LuxCoveWorld)
add_executable(LuxTidalCoveExport EXCLUDE_FROM_ALL Export.cpp)
target_link_libraries(LuxTidalCoveExport PRIVATE LuxCoveWorld)
lux_set_target_warnings(LuxTidalCoveExport)
lux_copy_runtime(LuxTidalCoveExport)
function(lux_link_tidal_cove target)
    target_sources(${target} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/SceneLayer.cpp")
    target_link_libraries(${target} PRIVATE LuxCoveWorld)
    add_dependencies(${target} LuxSampleAssets)
endfunction()
if(TARGET LuxPlayer)
    lux_link_tidal_cove(LuxPlayer)
endif()
if(LUX_BUILD_TESTS)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME SampleTidalCove_refraction
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/CheckRefraction.py"
                    "$<TARGET_FILE:SampleTidalCove>")
        add_test(NAME SampleTidalCove_optics
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/CheckOptics.py"
                    "$<TARGET_FILE:SampleTidalCove>")
        add_test(NAME SampleTidalCove_surf
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/CheckSurf.py"
                    "$<TARGET_FILE:SampleTidalCove>")
        set_tests_properties(SampleTidalCove_refraction SampleTidalCove_optics SampleTidalCove_surf PROPERTIES TIMEOUT 300
            LABELS "gpu;sample;water" ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
    endif()
    set_tests_properties(SampleTidalCove_smoke PROPERTIES TIMEOUT 240)
    add_test(NAME SampleTidalCove_contacts COMMAND SampleTidalCove --test-contacts)
    add_test(NAME SampleTidalCove_invalid COMMAND SampleTidalCove --time nan)
    add_test(NAME SampleTidalCove_benchmark COMMAND SampleTidalCove --benchmark --time 31 --frames 24 --size 640 360)
    set_tests_properties(SampleTidalCove_benchmark PROPERTIES TIMEOUT 180
        LABELS "gpu;sample;water" ENVIRONMENT "SDL_AUDIO_DRIVER=dummy"
        PASS_REGULAR_EXPRESSION "benchmark frames=24 .*errors=0")
    add_test(NAME SampleTidalCove_invalid_benchmark COMMAND SampleTidalCove --benchmark --frames 120 --time 38)
    add_test(NAME SampleTidalCove_grain_fracture
        COMMAND SampleTidalCove --fracture --benchmark --size 640 360 --frames 96)
    set_tests_properties(SampleTidalCove_grain_fracture PROPERTIES TIMEOUT 180
        LABELS "gpu;sample;physics" ENVIRONMENT "SDL_AUDIO_DRIVER=dummy"
        PASS_REGULAR_EXPRESSION "particles=8 fractures=1 .*errors=0")
    add_test(NAME SampleTidalCove_invalid_grain_view COMMAND SampleTidalCove --sand --fracture)
    add_test(NAME SampleTidalCove_full_density
        COMMAND SampleTidalCove --all-grains --sand --time 2.025 --benchmark --frames 2 --size 640 360)
    set_tests_properties(SampleTidalCove_full_density PROPERTIES TIMEOUT 240
        LABELS "gpu;sample;physics" ENVIRONMENT "SDL_AUDIO_DRIVER=dummy"
        PASS_REGULAR_EXPRESSION "bed_grains=[1-9][0-9]+ .*errors=0")
    set_tests_properties(SampleTidalCove_invalid SampleTidalCove_invalid_benchmark
        SampleTidalCove_invalid_grain_view PROPERTIES WILL_FAIL TRUE)
    set_tests_properties(SampleTidalCove_contacts SampleTidalCove_invalid SampleTidalCove_invalid_benchmark
        SampleTidalCove_invalid_grain_view PROPERTIES
        LABELS "headless;sample;water" TIMEOUT 25)
    # 2,328 single-threaded simulation steps take about 10 seconds in an unoptimized CI build.
    set_tests_properties(SampleTidalCove_contacts PROPERTIES TIMEOUT 120)
endif()
