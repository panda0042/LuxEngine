cmake_minimum_required(VERSION 3.24)
project(AstralMere LANGUAGES CXX)
find_package(LuxEngine CONFIG REQUIRED)
find_path(STB_INCLUDE_DIR NAMES stb_image.h PATH_SUFFIXES stb REQUIRED)
set(samples "${CMAKE_CURRENT_SOURCE_DIR}/../../samples")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
add_executable(AstralMere Main.cpp Temple.hpp
    "${samples}/AsterRidge/Landscape.cpp"
    "${samples}/Common/SampleApplication.cpp"
    "${samples}/Common/Artwork.cpp"
    "${samples}/Common/Utf8.cpp")
target_compile_features(AstralMere PRIVATE cxx_std_20)
target_include_directories(AstralMere PRIVATE "${samples}" "${STB_INCLUDE_DIR}")
target_link_libraries(AstralMere PRIVATE LuxEngine::Runtime LuxEngine::Engine)
if(MSVC)
    target_compile_options(AstralMere PRIVATE /utf-8 /permissive-)
endif()
lux_copy_runtime(AstralMere)
add_custom_target(MereSound
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/Audio" "$<TARGET_FILE_DIR:AstralMere>/assets"
    VERBATIM)
add_dependencies(AstralMere MereSound)
foreach(folder AsterRidge TropicalRock LakesideSunrise FrontierVegetation/norway-spruce)
    add_custom_command(TARGET AstralMere POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${samples}/Assets/${folder}" "$<TARGET_FILE_DIR:AstralMere>/assets/${folder}" VERBATIM)
endforeach()
add_custom_command(TARGET AstralMere POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "${samples}/Assets/FrontierVegetation/License.txt"
    "${samples}/Assets/FrontierVegetation/source-manifest.json"
    "$<TARGET_FILE_DIR:AstralMere>/assets/FrontierVegetation" VERBATIM)
enable_testing()
add_test(NAME Mere_usage COMMAND AstralMere --help)
add_test(NAME Mere_invalid COMMAND AstralMere --quality unknown)
set_tests_properties(Mere_invalid PROPERTIES WILL_FAIL TRUE TIMEOUT 10)
add_test(NAME Mere_smoke COMMAND AstralMere --smoke-test --quality balanced)
set_tests_properties(Mere_smoke PROPERTIES TIMEOUT 240 LABELS gpu ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
