lux_add_sample(SampleLakesideOcean Main.cpp Swimmer.cpp TropicalShore.cpp)
if(LUX_BUILD_TESTS)
    add_test(NAME SampleLakesideOcean_beach_smoke COMMAND SampleLakesideOcean --beach --smoke-test)
    set_tests_properties(SampleLakesideOcean_beach_smoke PROPERTIES TIMEOUT 45 LABELS "gpu;sample"
        WORKING_DIRECTORY "$<TARGET_FILE_DIR:SampleLakesideOcean>"
        ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;LUX_VULKAN_VALIDATION=sync")
    add_test(NAME SampleLakesideOcean_cinematic_smoke
        COMMAND SampleLakesideOcean --cinematic --dlss off --smoke-test)
    set_tests_properties(SampleLakesideOcean_cinematic_smoke PROPERTIES TIMEOUT 90
        LABELS "gpu;sample" WORKING_DIRECTORY "$<TARGET_FILE_DIR:SampleLakesideOcean>"
        ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;LUX_VULKAN_VALIDATION=sync")
endif()
