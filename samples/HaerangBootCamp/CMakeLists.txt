# 미니 해랑이 해병대 훈련소: 입소식·유격·IBS·사격·투척·수료식
add_library(HaerangBootCampRules STATIC BootCampGame.cpp)
target_include_directories(HaerangBootCampRules PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(HaerangBootCampRules PUBLIC LuxEngine::Engine)
lux_set_target_warnings(HaerangBootCampRules)

lux_add_sample(SampleHaerangBootCamp Main.cpp World.cpp Props.cpp Hud.cpp)
target_link_libraries(SampleHaerangBootCamp PRIVATE HaerangBootCampRules)
target_include_directories(SampleHaerangBootCamp SYSTEM PRIVATE "${LUX_SAMPLE_STB_INCLUDE_DIR}")
add_custom_target(HaerangBootCampAssets
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/Assets"
        "$<TARGET_FILE_DIR:SampleHaerangBootCamp>/assets/haerang-bootcamp"
    VERBATIM)
add_dependencies(SampleHaerangBootCamp HaerangBootCampAssets)

if(LUX_BUILD_TESTS)
    add_executable(HaerangBootCampRulesTests Tests/BootCampGameTest.cpp)
    target_link_libraries(HaerangBootCampRulesTests PRIVATE HaerangBootCampRules)
    lux_set_target_warnings(HaerangBootCampRulesTests)
    lux_copy_runtime(HaerangBootCampRulesTests)
    add_test(NAME HaerangBootCamp_rules COMMAND HaerangBootCampRulesTests)
    set_tests_properties(HaerangBootCamp_rules PROPERTIES LABELS "headless;sample" TIMEOUT 60)
endif()
