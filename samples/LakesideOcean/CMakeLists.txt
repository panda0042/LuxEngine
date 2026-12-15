lux_add_sample(SampleLakesideOcean Main.cpp Swimmer.cpp TropicalShore.cpp)
add_custom_target(LakesideOceanAudio
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:SampleLakesideOcean>/assets/LakesideOcean"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/../HaerangBootCamp/Assets/sfx/surf.wav"
        "$<TARGET_FILE_DIR:SampleLakesideOcean>/assets/LakesideOcean/surf.wav"
    VERBATIM)
add_dependencies(SampleLakesideOcean LakesideOceanAudio)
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
    add_test(NAME SampleLakesideOcean_showcase_smoke
        COMMAND SampleLakesideOcean --showcase --smoke-test)
    set_tests_properties(SampleLakesideOcean_showcase_smoke PROPERTIES TIMEOUT 90
        LABELS "gpu;sample" WORKING_DIRECTORY "$<TARGET_FILE_DIR:SampleLakesideOcean>"
        ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;LUX_VULKAN_VALIDATION=sync")
endif()
