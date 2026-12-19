function(check_arguments expected message_pattern)
    execute_process(COMMAND "${RUNNER}" ${ARGN}
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if(NOT "${result}" STREQUAL "${expected}" OR NOT "${output}${error}" MATCHES "${message_pattern}")
        message(SEND_ERROR "Arguments [${ARGN}] expected ${expected} / ${message_pattern}, got ${result}: ${output}${error}")
    endif()
endfunction()

check_arguments(1 "Unknown section: missing_suite" missing_suite)
check_arguments(1 "Unknown section: missing_suite" basics missing_suite)
check_arguments(1 "Unknown option: --typo" --typo)
check_arguments(1 "Missing value for --total" --total)
check_arguments(1 "Missing value for --stop-file" --stop-file --heavy)
check_arguments(1 "Invalid value for --scene-frames" stress --scene-frames 12x)
check_arguments(1 "Invalid value for --frames-per-size" --frames-per-size -1)
check_arguments(1 "Invalid value for --wobble-frames" --wobble-frames 0)
check_arguments(1 "Invalid value for --capture-every" --capture-every 2147483648)
check_arguments(1 "Invalid value for --total" --total 9223372036854775808)
check_arguments(1 "Invalid value for --until" --until 24:00)
check_arguments(1 "Invalid value for --until" --until 11:60)
check_arguments(1 "Invalid value for --until" --until 12:34x)

check_arguments(77 "SKIP: no window-system display")
check_arguments(77 "SKIP: no window-system display" basics drawing basics)
check_arguments(77 "SKIP: no window-system display" endurance stress mix grow --until 23:59
    --total 1000 --frames-per-size 10 --capture-every 0 --scene-frames 2 --stop-file stop.txt
    --wobble-frames 1 --heavy --extreme)
