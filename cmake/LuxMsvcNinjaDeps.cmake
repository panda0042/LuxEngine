if(NOT WIN32 OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" OR NOT CMAKE_GENERATOR MATCHES "^Ninja")
    return()
endif()

function(_lux_detect_msvc_includes)
    set(probe "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/LuxMsvcNinjaDeps")
    file(CONFIGURE OUTPUT "${probe}/LuxMsvcDependencyProbe.h" CONTENT "#pragma once\n")
    file(CONFIGURE OUTPUT "${probe}/probe.cpp" CONTENT "#include \"LuxMsvcDependencyProbe.h\"\n")

    # cl can emit UTF-8 even when CMake decodes child output using a legacy console code page.
    foreach(encoding IN ITEMS NONE AUTO)
        execute_process(
            COMMAND "${CMAKE_CXX_COMPILER}" /nologo /showIncludes /Zs probe.cpp
            WORKING_DIRECTORY "${probe}"
            OUTPUT_VARIABLE output
            ERROR_VARIABLE output
            RESULT_VARIABLE result
            ENCODING ${encoding})
        if(NOT result EQUAL 0 OR NOT output MATCHES
            "(^|\n)([^\r\n]*:)[ \t]+[^\r\n]*[/\\\\]LuxMsvcDependencyProbe\\.h(\r?\n|$)")
            message(FATAL_ERROR "MSVC /showIncludes failed to report a dependency for Ninja.\n${output}")
        endif()
        set(prefix "${CMAKE_MATCH_2}")
        file(WRITE "${probe}/prefix.txt" "${prefix}")
        file(STRINGS "${probe}/prefix.txt" decoded ENCODING UTF-8)
        if(decoded STREQUAL prefix)
            set(CMAKE_CL_SHOWINCLUDES_PREFIX "${prefix} " PARENT_SCOPE)
            # Ninja writes one rules file from the root, even for packages found in a subdirectory.
            set_property(DIRECTORY "${CMAKE_SOURCE_DIR}" PROPERTY LUX_MSVC_PREFIX "${prefix} ")
            cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL
                get_property CMAKE_CL_SHOWINCLUDES_PREFIX DIRECTORY PROPERTY LUX_MSVC_PREFIX)
            return()
        endif()
    endforeach()
    message(FATAL_ERROR "Cannot decode the MSVC /showIncludes prefix. Use the same UTF-8 console input and output encoding.")
endfunction()

_lux_detect_msvc_includes()
