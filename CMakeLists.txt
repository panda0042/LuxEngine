cmake_minimum_required(VERSION 3.24)

project(LuxEngine VERSION 0.1.0 LANGUAGES CXX C)

include(cmake/LuxMsvcNinjaDeps.cmake)

# -------------------------------------------------------------
# C++20 Standard Configuration
# -------------------------------------------------------------
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# -------------------------------------------------------------
# Global Binary Output Directories & Cross-Platform RPATH
# -------------------------------------------------------------
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

# Ensure Linux and macOS find shared libraries in the same directory
set(CMAKE_BUILD_RPATH_USE_ORIGIN TRUE)
set(CMAKE_BUILD_WITH_INSTALL_RPATH TRUE)
if(APPLE)
    set(CMAKE_INSTALL_RPATH
        "@executable_path;@executable_path/../lib;@executable_path/../../..;@executable_path/../../../lib")
elseif(UNIX)
    set(CMAKE_INSTALL_RPATH "$ORIGIN;$ORIGIN/../lib")
endif()

foreach(OUTPUTCONFIG ${CMAKE_CONFIGURATION_TYPES})
    string(TOUPPER ${OUTPUTCONFIG} OUTPUTCONFIG_UPPER)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${OUTPUTCONFIG_UPPER} "${CMAKE_BINARY_DIR}/bin/${OUTPUTCONFIG}")
    set(CMAKE_LIBRARY_OUTPUT_DIRECTORY_${OUTPUTCONFIG_UPPER} "${CMAKE_BINARY_DIR}/bin/${OUTPUTCONFIG}")
    set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY_${OUTPUTCONFIG_UPPER} "${CMAKE_BINARY_DIR}/lib/${OUTPUTCONFIG}")
endforeach()

# Debug and Release engine libraries are installed side by side into one SDK; without a suffix the
# second install overwrites the first and games fail to link (MSVC runtime mismatch).
if(NOT DEFINED CMAKE_DEBUG_POSTFIX)
    set(CMAKE_DEBUG_POSTFIX d)
endif()

# -------------------------------------------------------------
# Include Custom CMake Modules
# -------------------------------------------------------------
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(CompilerWarnings)
include(ImportedConfigurations)
include(Dependencies)
include(Shaders)
include(Models)
include(Branding)
include(Dotnet)
option(LUX_BUILD_SAMPLES "Build standalone samples" ON)
option(LUX_BUILD_TESTS "Build engine tests" ON)
option(LUX_BUILD_TOOLS "Build development tools" ON)
option(LUX_BUILD_EDITOR "Build the separate Qt 6 editor" OFF)
if(LUX_BUILD_TESTS)
    enable_testing()
    add_test(NAME CMake_dotnet_host_discovery COMMAND ${CMAKE_COMMAND}
        "-DTEST_ROOT=${CMAKE_BINARY_DIR}/cmake-tests"
        -P "${CMAKE_SOURCE_DIR}/cmake/tests/DotnetHostTest.cmake")
    set_tests_properties(CMake_dotnet_host_discovery PROPERTIES LABELS headless TIMEOUT 30)
    add_test(NAME CMake_imported_configurations COMMAND ${CMAKE_COMMAND}
        "-DTEST_ROOT=${CMAKE_BINARY_DIR}/cmake-tests/imported-configurations"
        "-DTEST_GENERATOR=${CMAKE_GENERATOR}"
        -P "${CMAKE_SOURCE_DIR}/cmake/tests/ImportedConfigurationTest.cmake")
    set_tests_properties(CMake_imported_configurations PROPERTIES LABELS headless TIMEOUT 60)
endif()

# -------------------------------------------------------------
# Subdirectories
# -------------------------------------------------------------
set(LUX_FORGE_ROOT "${CMAKE_SOURCE_DIR}/Engine/ThirdParty/TheForge" CACHE PATH "The Forge source checkout")
add_subdirectory(Engine)
if(LUX_BUILD_SAMPLES)
    add_subdirectory(samples)
else()
    file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/LuxSampleContent.txt" CONTENT "")
endif()
if(LUX_BUILD_TOOLS)
    add_subdirectory(tools)
endif()
if(LUX_BUILD_EDITOR)
    add_subdirectory(Editor)
endif()

if(LUX_BUILD_TESTS)
    add_subdirectory(Engine/Tests)
endif()

# The Forge supplies the native renderer for each supported desktop platform.
include(TheForge)
if(LUX_BUILD_TESTS)
    add_test(NAME Assets_basic_models_integrity COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tools/VerifyBasicModels.py" --json)
    set_tests_properties(Assets_basic_models_integrity PROPERTIES
        LABELS "headless;assets;fbx" TIMEOUT 30)
endif()

include(CMakePackageConfigHelpers)
configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/LuxEngineConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/LuxEngineConfig.cmake"
    INSTALL_DESTINATION lib/cmake/LuxEngine
)
set(_lux_sdk_compatibility SameMajorVersion)
if(PROJECT_VERSION_MAJOR EQUAL 0)
    set(_lux_sdk_compatibility SameMinorVersion)
endif()
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/LuxEngineConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY ${_lux_sdk_compatibility}
)

install(TARGETS LuxEngine LuxRuntime EXPORT LuxEngineTargets
    ARCHIVE DESTINATION lib
    LIBRARY DESTINATION lib
    RUNTIME DESTINATION bin
    INCLUDES DESTINATION include
)
if(WIN32 AND TARGET SDL3::SDL3-shared)
    install(FILES $<TARGET_FILE:SDL3::SDL3-shared> DESTINATION bin)
endif()
get_target_property(_lux_jolt_library_type Jolt::Jolt TYPE)
if(_lux_jolt_library_type STREQUAL "SHARED_LIBRARY")
    install(FILES $<TARGET_FILE:Jolt::Jolt> DESTINATION bin)
endif()
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/docs/licenses/" DESTINATION share/LuxEngine/licenses)
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/docs/licenses/" DESTINATION licenses)
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/Engine/Tests/Fixtures/MinimalGame/" DESTINATION share/LuxEngine/examples/MinimalGame)
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/Engine/Tests/Fixtures/MinimalGame/" DESTINATION examples/MinimalGame)
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/README.md" DESTINATION .)
install(EXPORT LuxEngineTargets NAMESPACE LuxEngine:: DESTINATION lib/cmake/LuxEngine)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/LuxEngineConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/LuxEngineConfigVersion.cmake"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/LuxStage.cmake"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/LuxMsvcNinjaDeps.cmake"
    DESTINATION lib/cmake/LuxEngine
)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/LuxEngineConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/LuxEngineConfigVersion.cmake"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/LuxStage.cmake"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/LuxMsvcNinjaDeps.cmake"
    DESTINATION cmake/LuxEngine
)
