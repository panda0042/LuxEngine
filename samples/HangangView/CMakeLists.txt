cmake_minimum_required(VERSION 3.24)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(HangangView LANGUAGES CXX)
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    find_package(LuxEngine CONFIG REQUIRED)
    add_executable(SampleHangangView Main.cpp HangangGeometry.cpp)
    target_link_libraries(SampleHangangView PRIVATE LuxEngine::Engine)
    lux_copy_runtime(SampleHangangView NO_PROJECT_CONTENT)
else()
    lux_add_sample(SampleHangangView Main.cpp HangangGeometry.cpp)
endif()
if(MSVC)
    target_compile_options(SampleHangangView PRIVATE /utf-8)
endif()

find_package(Python3 3.8 REQUIRED COMPONENTS Interpreter)
set(_hangang_sky "${CMAKE_CURRENT_BINARY_DIR}/blue-hour.hdr")
add_custom_command(OUTPUT "${_hangang_sky}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/GenerateBlueHour.py" "${_hangang_sky}"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/GenerateBlueHour.py"
    VERBATIM)
set(_hangang_maps)
foreach(material concrete wood)
    foreach(map albedo normal roughness)
        list(APPEND _hangang_maps "${CMAKE_CURRENT_BINARY_DIR}/${material}-${map}.png")
    endforeach()
endforeach()
add_custom_command(OUTPUT ${_hangang_maps}
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/GenerateMaterials.py" "${CMAKE_CURRENT_BINARY_DIR}"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/GenerateMaterials.py"
    VERBATIM)
set(_hangang_assets "$<TARGET_FILE_DIR:SampleHangangView>/assets")
add_custom_target(HangangViewAssets
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_hangang_assets}/HangangView"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_hangang_sky}" ${_hangang_maps} "${_hangang_assets}/HangangView"
    DEPENDS "${_hangang_sky}" ${_hangang_maps}
    VERBATIM)
add_dependencies(SampleHangangView HangangViewAssets)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    foreach(asset RockyGravel FrontierAsphalt)
        add_custom_command(TARGET SampleHangangView POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/../Assets/${asset}" "${_hangang_assets}/${asset}"
            VERBATIM)
    endforeach()
endif()
