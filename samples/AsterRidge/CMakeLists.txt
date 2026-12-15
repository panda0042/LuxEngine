lux_add_sample(SampleAsterRidge Main.cpp Landscape.cpp)
if(LUX_BUILD_TESTS)
    add_executable(LuxAsterRidgeTests LandscapeTest.cpp Landscape.cpp)
    target_link_libraries(LuxAsterRidgeTests PRIVATE LuxEngine::Engine)
    lux_set_target_warnings(LuxAsterRidgeTests)
    lux_copy_runtime(LuxAsterRidgeTests)
    add_test(NAME SampleAsterRidge_terrain COMMAND LuxAsterRidgeTests)
    set_tests_properties(SampleAsterRidge_terrain PROPERTIES TIMEOUT 10 LABELS "headless;sample")
    add_test(NAME SampleAsterRidge_quality COMMAND SampleAsterRidge
        --ice-detail --size 960x540 --aa dlaa --gi on --frames 3)
    set_tests_properties(SampleAsterRidge_quality PROPERTIES TIMEOUT 120 LABELS "gpu;sample"
        WORKING_DIRECTORY "$<TARGET_FILE_DIR:SampleAsterRidge>"
        ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;LUX_VULKAN_VALIDATION=sync")
    add_test(NAME SampleAsterRidge_balanced COMMAND SampleAsterRidge
        --ice-detail --size 960x540 --aa quality --gi balanced --reflections --frames 4)
    set_tests_properties(SampleAsterRidge_balanced PROPERTIES TIMEOUT 180 LABELS "gpu;sample"
        WORKING_DIRECTORY "$<TARGET_FILE_DIR:SampleAsterRidge>"
        ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;LUX_VULKAN_VALIDATION=sync")
    add_test(NAME SampleAsterRidge_winter COMMAND SampleAsterRidge
        --winter --size 960x540 --aa quality --gi balanced --reflections --frames 4)
    set_tests_properties(SampleAsterRidge_winter PROPERTIES TIMEOUT 180 LABELS "gpu;sample"
        WORKING_DIRECTORY "$<TARGET_FILE_DIR:SampleAsterRidge>"
        ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;LUX_VULKAN_VALIDATION=sync")
    set_tests_properties(SampleAsterRidge_winter PROPERTIES
        PASS_REGULAR_EXPRESSION "culling=cpu indirect=0")
    if(WIN32)
        add_test(NAME SampleAsterRidge_winter_gpu COMMAND SampleAsterRidge
            --winter --size 960x540 --aa quality --gi balanced --reflections --gpu-culling --frames 6)
        set_tests_properties(SampleAsterRidge_winter_gpu PROPERTIES TIMEOUT 180 LABELS "gpu;sample"
            WORKING_DIRECTORY "$<TARGET_FILE_DIR:SampleAsterRidge>"
            ENVIRONMENT "SDL_AUDIO_DRIVER=dummy"
            PASS_REGULAR_EXPRESSION "culling=gpu indirect=[1-9][0-9]*")
    endif()
    add_test(NAME SampleAsterRidge_invalid_reflections COMMAND SampleAsterRidge
        --reflections --frames 1)
    set_tests_properties(SampleAsterRidge_invalid_reflections PROPERTIES WILL_FAIL TRUE TIMEOUT 10
        LABELS "headless;sample")
    add_test(NAME SampleAsterRidge_flight_benchmark COMMAND SampleAsterRidge
        --winter --size 960x540 --benchmark --max-fps)
    set_tests_properties(SampleAsterRidge_flight_benchmark PROPERTIES TIMEOUT 180 LABELS "gpu;sample"
        PASS_REGULAR_EXPRESSION "frames=360.*fps=.*low1="
        WORKING_DIRECTORY "$<TARGET_FILE_DIR:SampleAsterRidge>" ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
    add_test(NAME SampleAsterRidge_invalid_aa COMMAND SampleAsterRidge
        --winter --aa invalid --frames 1)
    set_tests_properties(SampleAsterRidge_invalid_aa PROPERTIES WILL_FAIL TRUE TIMEOUT 10
        LABELS "headless;sample")
    add_test(NAME SampleAsterRidge_invalid_profile COMMAND SampleAsterRidge --max-fps --frames 1)
    set_tests_properties(SampleAsterRidge_invalid_profile PROPERTIES WILL_FAIL TRUE TIMEOUT 10
        LABELS "headless;sample")
    add_test(NAME SampleAsterRidge_invalid_benchmark COMMAND SampleAsterRidge
        --winter --benchmark --frames 3)
    set_tests_properties(SampleAsterRidge_invalid_benchmark PROPERTIES WILL_FAIL TRUE
        TIMEOUT 10 LABELS "headless;sample")
    add_test(NAME SampleAsterRidge_invalid_gi COMMAND SampleAsterRidge
        --ice-detail --gi unknown --frames 1)
    set_tests_properties(SampleAsterRidge_invalid_gi PROPERTIES WILL_FAIL TRUE TIMEOUT 10
        LABELS "headless;sample")
    add_test(NAME SampleAsterRidge_invalid_size COMMAND SampleAsterRidge
        --ice-detail --size 1920x0 --frames 1)
    set_tests_properties(SampleAsterRidge_invalid_size PROPERTIES WILL_FAIL TRUE TIMEOUT 10
        LABELS "headless;sample")
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/occupied/existing.txt" "preserve")
    add_test(NAME SampleAsterRidge_protect_sequence COMMAND SampleAsterRidge
        --ice-detail --sequence "${CMAKE_CURRENT_BINARY_DIR}/occupied")
    set_tests_properties(SampleAsterRidge_protect_sequence PROPERTIES WILL_FAIL TRUE TIMEOUT 10
        LABELS "headless;sample")
    add_test(NAME SampleAsterRidge_ice_detail COMMAND SampleAsterRidge --ice-detail --smoke-test)
    set_tests_properties(SampleAsterRidge_ice_detail PROPERTIES TIMEOUT 90 LABELS "gpu;sample"
        WORKING_DIRECTORY "$<TARGET_FILE_DIR:SampleAsterRidge>"
        ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;LUX_VULKAN_VALIDATION=sync")
endif()
