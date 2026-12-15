set(_lux_msvc_probe "${CMAKE_BINARY_DIR}/CMakeFiles/LuxMsvcNinjaDeps")
file(CONFIGURE OUTPUT "${_lux_msvc_probe}/LuxMsvcDependencyProbe.h" CONTENT "#pragma once\n")
file(CONFIGURE OUTPUT "${_lux_msvc_probe}/probe.cpp"
    CONTENT "#include \"LuxMsvcDependencyProbe.h\"\n")
execute_process(
    COMMAND "${CMAKE_CXX_COMPILER}" /nologo /showIncludes /Zs probe.cpp
    WORKING_DIRECTORY "${_lux_msvc_probe}"
    OUTPUT_VARIABLE _lux_msvc_probe_output
    ERROR_VARIABLE _lux_msvc_probe_output
    RESULT_VARIABLE _lux_msvc_probe_result
    ENCODING NONE)

if(NOT _lux_msvc_probe_result EQUAL 0 OR NOT _lux_msvc_probe_output MATCHES
    "(^|\n)([^\r\n]*:)[ \t]+[^\r\n]*[/\\\\]LuxMsvcDependencyProbe\\.h(\r?\n|$)")
    message(FATAL_ERROR "MSVC /showIncludes failed to report a dependency for Ninja.\n${_lux_msvc_probe_output}")
endif()
set(CMAKE_CL_SHOWINCLUDES_PREFIX "${CMAKE_MATCH_2} ")
