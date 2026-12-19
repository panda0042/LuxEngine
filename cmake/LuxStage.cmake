cmake_minimum_required(VERSION 3.24)

# Several consumers can deploy to the same directory during one parallel build.
function(stage operation source destination)
    cmake_path(NORMAL_PATH destination)
    set(key "${destination}")
    if(CMAKE_HOST_WIN32)
        string(TOLOWER "${key}" key)
    endif()
    string(SHA256 key "${key}")
    file(LOCK "${lock_dir}/${key}.lock" GUARD FUNCTION TIMEOUT 120)
    file(MAKE_DIRECTORY "${destination}")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E "${operation}" "${source}" "${destination}"
                    COMMAND_ERROR_IS_FATAL ANY)
endfunction()

file(STRINGS "${manifest}" files ENCODING UTF-8)
while(files)
    list(POP_FRONT files operation source destination)
    if(NOT operation MATCHES "^(copy_directory|copy_if_different)$" OR NOT source OR NOT destination)
        message(FATAL_ERROR "Invalid deployment entry in ${manifest}")
    endif()
    stage("${operation}" "${source}" "${destination}")
endwhile()
