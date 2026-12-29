cmake_minimum_required(VERSION 3.25)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(TidalCove LANGUAGES CXX)
    find_package(LuxEngine CONFIG REQUIRED)
    include(CTest)
    set(LUX_BUILD_TESTS ${BUILD_TESTING})
    include(../../cmake/CompilerWarnings.cmake)
    add_subdirectory(../Common Common)
    add_executable(SampleTidalCove Main.cpp)
    target_link_libraries(SampleTidalCove PRIVATE LuxSampleSupport)
    lux_set_target_warnings(SampleTidalCove)
    lux_copy_runtime(SampleTidalCove)
    set(_cove_assets "$<TARGET_FILE_DIR:SampleTidalCove>/assets")
    add_custom_target(LuxSampleAssets
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_cove_assets}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/../Assets/LICENSES.txt" "${_cove_assets}"
        VERBATIM)
    foreach(folder TidalCove TropicalCoast TropicalRock HaeundaeSky LakesideOcean)
        add_custom_command(TARGET LuxSampleAssets POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/../Assets/${folder}" "${_cove_assets}/${folder}"
            VERBATIM)
    endforeach()
    add_dependencies(SampleTidalCove LuxSampleAssets)
    add_custom_command(TARGET LuxSampleAssets POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:SampleTidalCove>/scenes"
        VERBATIM)
    foreach(scene TidalCove TidalCoveOcean TidalCoveReef TidalCoveSunset TidalCoveField TidalCoveGrains)
        add_custom_command(TARGET LuxSampleAssets POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/${scene}.lux"
                "$<TARGET_FILE_DIR:SampleTidalCove>/scenes/"
            VERBATIM)
    endforeach()
    if(LUX_BUILD_TESTS)
        add_test(NAME SampleTidalCove_smoke COMMAND SampleTidalCove --smoke-test)
        set_tests_properties(SampleTidalCove_smoke PROPERTIES LABELS "gpu;sample;water"
            ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
    endif()
else()
    lux_add_sample(SampleTidalCove Main.cpp)
endif()

add_library(LuxCoveWorld STATIC Simulation.cpp World.cpp Breakers.cpp Grains.cpp Cove.hpp RowJobs.hpp)
target_link_libraries(LuxCoveWorld PUBLIC LuxEngine::Engine)
lux_set_target_warnings(LuxCoveWorld)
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
    add_executable(TidalCoveCoastTests CoastTest.cpp)
    target_link_libraries(TidalCoveCoastTests PRIVATE LuxCoveWorld)
    lux_set_target_warnings(TidalCoveCoastTests)
    lux_copy_runtime(TidalCoveCoastTests)
    add_test(NAME SampleTidalCove_coast COMMAND TidalCoveCoastTests)
    set_tests_properties(SampleTidalCove_coast PROPERTIES LABELS "headless;sample;water" TIMEOUT 90)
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
        add_test(NAME SampleTidalCove_repeat
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/CheckRepeat.py"
                    "$<TARGET_FILE:SampleTidalCove>")
        add_test(NAME SampleTidalCove_breakers
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/CheckBreakers.py"
                    "$<TARGET_FILE:SampleTidalCove>")
        add_test(NAME SampleTidalCove_grade
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/BuildGrade.py"
                    "${CMAKE_CURRENT_SOURCE_DIR}/../Assets/TidalCove" --check)
        set_tests_properties(SampleTidalCove_grade PROPERTIES LABELS "headless;sample;water" TIMEOUT 20)
        set_tests_properties(SampleTidalCove_refraction SampleTidalCove_optics SampleTidalCove_surf
            SampleTidalCove_repeat SampleTidalCove_breakers PROPERTIES TIMEOUT 300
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
    add_test(NAME SampleTidalCove_invalid_reef COMMAND SampleTidalCove --reef --bubbles)
    add_test(NAME SampleTidalCove_invalid_sunset COMMAND SampleTidalCove --field --sunset)
    add_test(NAME SampleTidalCove_window COMMAND SampleTidalCove --windowed --ocean --test-window)
    set_tests_properties(SampleTidalCove_window PROPERTIES LABELS "gpu;sample;window"
        ENVIRONMENT "SDL_AUDIO_DRIVER=dummy" TIMEOUT 90 PASS_REGULAR_EXPRESSION "window_sizes=3")
    add_test(NAME SampleTidalCove_invalid_window COMMAND SampleTidalCove --windowed --fullscreen)
    set_tests_properties(SampleTidalCove_invalid_window PROPERTIES LABELS "headless;sample;window"
        WILL_FAIL TRUE TIMEOUT 15)
    set_tests_properties(SampleTidalCove_invalid_reef SampleTidalCove_invalid_sunset PROPERTIES
        LABELS "headless;sample;water" WILL_FAIL TRUE TIMEOUT 15)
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
