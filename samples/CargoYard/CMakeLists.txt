lux_add_sample(SampleCargoYard Main.cpp)
if(LUX_BUILD_TESTS)
    add_test(NAME SampleCargoYard_tour COMMAND SampleCargoYard --tour)
    set_tests_properties(SampleCargoYard_tour PROPERTIES TIMEOUT 90 LABELS "gpu;sample"
        WORKING_DIRECTORY "$<TARGET_FILE_DIR:SampleCargoYard>"
        ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;LUX_VULKAN_VALIDATION=sync")
endif()
