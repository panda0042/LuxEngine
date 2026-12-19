cmake_minimum_required(VERSION 3.24)
project(MinimalGame LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Find installed LuxEngine SDK
if(WIN32)
    # Exercise native Windows separators even when CI supplies forward slashes.
    file(TO_NATIVE_PATH "${CMAKE_CURRENT_BINARY_DIR}/Users/SDK Test" _test_home)
    set(ENV{HOME} "${_test_home}")
    if(Jolt_DIR)
        file(TO_NATIVE_PATH "${Jolt_DIR}" _test_jolt)
        set(ENV{LUX_JOLT_ROOT} "${_test_jolt}")
    endif()
endif()
find_package(LuxEngine CONFIG REQUIRED)

add_executable(MinimalGame main.cpp)
target_link_libraries(MinimalGame PRIVATE LuxEngine::Engine LuxEngine::Runtime)

# Copies shaders and runtime DLLs (e.g. SDL3.dll) next to the executable
if(COMMAND lux_copy_runtime)
    lux_copy_runtime(MinimalGame)
elseif(COMMAND lux_copy_shaders)
    lux_copy_shaders(MinimalGame)
endif()
