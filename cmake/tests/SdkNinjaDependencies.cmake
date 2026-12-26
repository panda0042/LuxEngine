if(NOT IS_DIRECTORY "${SDK_PREFIX}/lib/cmake/LuxEngine" OR NOT TEST_ROOT OR EXISTS "${TEST_ROOT}")
    message(FATAL_ERROR "Expected an installed SDK and a fresh Ninja test directory")
endif()

file(MAKE_DIRECTORY "${TEST_ROOT}/game")
file(WRITE "${TEST_ROOT}/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.24)
project(HeaderTracking LANGUAGES CXX)
if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    message(FATAL_ERROR "Run this regression in an MSVC developer shell")
endif()
set(CMAKE_CL_SHOWINCLUDES_PREFIX "Mismatched locale: ")
add_subdirectory(game)
]=])
file(WRITE "${TEST_ROOT}/game/CMakeLists.txt" [=[
find_package(LuxEngine CONFIG REQUIRED)
add_executable(HeaderTracking main.cpp)
target_compile_features(HeaderTracking PRIVATE cxx_std_20)
target_link_libraries(HeaderTracking PRIVATE LuxEngine::Engine)
]=])
file(WRITE "${TEST_ROOT}/game/main.cpp" "#include \"Indirect.hpp\"\nint main() { return version; }\n")
file(WRITE "${TEST_ROOT}/game/Indirect.hpp" "#include \"Version.hpp\"\n")
set(header "${TEST_ROOT}/game/Version.hpp")
file(WRITE "${header}" "constexpr int version = 10;\n")
set(build "${TEST_ROOT}/bin")
execute_process(COMMAND "${CMAKE_COMMAND}" -S "${TEST_ROOT}" -B "${build}" -G Ninja
    -DCMAKE_BUILD_TYPE=Release
    "-DLuxEngine_DIR=${SDK_PREFIX}/lib/cmake/LuxEngine"
    "-DJolt_DIR=${SDK_PREFIX}/lib/cmake/Jolt"
    "-DSDL3_DIR=${SDK_PREFIX}/share/sdl3"
    -DCMAKE_FIND_USE_PACKAGE_REGISTRY=FALSE -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=FALSE
    COMMAND_ERROR_IS_FATAL ANY)

set(exe "${build}/game/HeaderTracking.exe")
function(check_version expected)
    execute_process(COMMAND "${CMAKE_COMMAND}" --build "${build}" COMMAND_ERROR_IS_FATAL ANY)
    execute_process(COMMAND "${exe}" RESULT_VARIABLE actual)
    if(NOT actual STREQUAL "${expected}")
        message(FATAL_ERROR "Expected header value ${expected}, got ${actual}")
    endif()
endfunction()

check_version(10)
file(WRITE "${header}" "constexpr int version = 20;\n")
check_version(20)
file(TIMESTAMP "${exe}" before "%s.%f" UTC)
check_version(20)
file(TIMESTAMP "${exe}" after "%s.%f" UTC)
if(NOT before STREQUAL after)
    message(FATAL_ERROR "An unchanged consumer was relinked")
endif()
