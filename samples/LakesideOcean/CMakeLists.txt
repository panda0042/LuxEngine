lux_add_sample(SampleLakesideOcean Main.cpp Northlight.cpp)
if(LUX_BUILD_TESTS)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME SampleLakesideOcean_northlight
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/CheckNorthlight.py"
                    "$<TARGET_FILE:SampleLakesideOcean>")
        set_tests_properties(SampleLakesideOcean_northlight PROPERTIES TIMEOUT 300 LABELS "gpu;sample;water"
            ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;LUX_VULKAN_VALIDATION=sync")
        add_test(NAME SampleLakesideOcean_output
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/CheckOutput.py"
                    "$<TARGET_FILE:SampleLakesideOcean>")
        set_tests_properties(SampleLakesideOcean_output PROPERTIES TIMEOUT 380 LABELS "gpu;sample"
            ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;LUX_VULKAN_VALIDATION=sync")
    endif()
    add_test(NAME SampleLakesideOcean_beach_smoke COMMAND SampleLakesideOcean --beach --smoke-test)
    set_tests_properties(SampleLakesideOcean_beach_smoke PROPERTIES TIMEOUT 45 LABELS "gpu;sample"
        WORKING_DIRECTORY "$<TARGET_FILE_DIR:SampleLakesideOcean>"
        ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;LUX_VULKAN_VALIDATION=sync")
    add_test(NAME SampleLakesideOcean_cinematic_smoke
        COMMAND SampleLakesideOcean --cinematic --dlss off --smoke-test)
    set_tests_properties(SampleLakesideOcean_cinematic_smoke PROPERTIES TIMEOUT 90
        LABELS "gpu;sample" WORKING_DIRECTORY "$<TARGET_FILE_DIR:SampleLakesideOcean>"
        ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;LUX_VULKAN_VALIDATION=sync")
    add_test(NAME SampleLakesideOcean_showcase_smoke
        COMMAND SampleLakesideOcean --showcase --smoke-test)
    set_tests_properties(SampleLakesideOcean_showcase_smoke PROPERTIES TIMEOUT 90
        LABELS "gpu;sample" WORKING_DIRECTORY "$<TARGET_FILE_DIR:SampleLakesideOcean>"
        ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;LUX_VULKAN_VALIDATION=sync")
endif()
