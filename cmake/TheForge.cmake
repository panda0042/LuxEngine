# The Forge source is installed separately; configuring this project never downloads it.
set(LUX_ENABLE_FORGE ON)
set(LUX_FORGE_REVISION "cd5046893faba2dc7869243873bf01f02a6f0df9")
set(TF "${LUX_FORGE_ROOT}/Common_3")
if(NOT EXISTS "${TF}/Graphics/Interfaces/IGraphics.h")
    message(FATAL_ERROR "The Forge source is required. Set LUX_FORGE_ROOT to revision ${LUX_FORGE_REVISION}; see docs/TheForge.md.")
endif()
if(EXISTS "${LUX_FORGE_ROOT}/.git")
    find_package(Git QUIET)
    if(GIT_FOUND)
        execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${LUX_FORGE_ROOT}" rev-parse HEAD
            RESULT_VARIABLE _lux_forge_git_result OUTPUT_VARIABLE _lux_forge_head
            OUTPUT_STRIP_TRAILING_WHITESPACE)
        if(NOT _lux_forge_git_result EQUAL 0 OR NOT _lux_forge_head STREQUAL LUX_FORGE_REVISION)
            message(FATAL_ERROR "The Forge revision mismatch. Expected ${LUX_FORGE_REVISION}, found ${_lux_forge_head}")
        endif()
    else()
        message(WARNING "Git unavailable. Only the Forge configuration and header checks will run.")
    endif()
endif()
find_package(Threads REQUIRED)
find_package(Python3 3.8 REQUIRED COMPONENTS Interpreter)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${TF}/Application/Config.h")
file(READ "${TF}/Application/Config.h" LUX_FORGE_CONFIG)
string(SHA256 _lux_forge_config_hash "${LUX_FORGE_CONFIG}")
if(NOT _lux_forge_config_hash STREQUAL "5aa751b7d306706b854c8d7d4134f9fadac6ba9eb14a1072ffb195b031a6f057")
    message(WARNING "The Forge Config.h differs from revision ${LUX_FORGE_REVISION}. Check local changes.")
endif()
if(NOT LUX_FORGE_CONFIG MATCHES "#if defined[(]EXTERNAL_CONFIG_FILEPATH[)]" OR
   NOT LUX_FORGE_CONFIG MATCHES "#if [(]_MSC_VER == 1929[)]")
    message(FATAL_ERROR "Unexpected Forge Config.h directives. Expected ${LUX_FORGE_REVISION}.")
endif()
string(REPLACE "#if defined(EXTERNAL_CONFIG_FILEPATH)" "#if 0 // LuxEngine generated copy"
    LUX_FORGE_CONFIG "${LUX_FORGE_CONFIG}")
foreach(feature ENABLE_FORGE_SCRIPTING ENABLE_FORGE_RELOAD_SHADER ENABLE_FORGE_UI ENABLE_FORGE_FONTS
        ENABLE_FORGE_INPUT ENABLE_FORGE_ANIMATION_DEBUG ENABLE_FORGE_MATERIALS ENABLE_ZIP_FILESYSTEM
        ENABLE_SCREENSHOT ENABLE_PROFILER ENABLE_MESHOPTIMIZER ENABLE_THREAD_PERFORMANCE_STATS)
    if(NOT LUX_FORGE_CONFIG MATCHES "(^|[\r\n])#define ${feature}[\r\n]")
        message(FATAL_ERROR "Cannot disable ${feature} in Forge Config.h. Expected ${LUX_FORGE_REVISION}.")
    endif()
    string(REGEX REPLACE "#define ${feature}([\r\n])" "// #define ${feature} (off in LuxEngine)\\1"
        LUX_FORGE_CONFIG "${LUX_FORGE_CONFIG}")
endforeach()
string(REPLACE "#if (_MSC_VER == 1929)" "#if (_MSC_VER >= 1929)" LUX_FORGE_CONFIG "${LUX_FORGE_CONFIG}")
set(LUX_FORGE_CONFIG_DIR "${CMAKE_BINARY_DIR}/forge")
file(MAKE_DIRECTORY "${LUX_FORGE_CONFIG_DIR}")
file(WRITE "${LUX_FORGE_CONFIG_DIR}/LuxForgeConfig.h.tmp" "${LUX_FORGE_CONFIG}")
configure_file("${LUX_FORGE_CONFIG_DIR}/LuxForgeConfig.h.tmp" "${LUX_FORGE_CONFIG_DIR}/LuxForgeConfig.h" COPYONLY)
set(TF_THIRD "${TF}/Graphics/ThirdParty/OpenSource")
set(LUX_FORGE_SOURCES
    # Utilities and OS layer (memory, files, logging, threads, timers)
    ${TF}/Utilities/FileSystem/FileSystem.c
    ${TF}/Utilities/Log/Log.c
    ${TF}/Utilities/Math/Algorithms.c
    ${TF}/Utilities/Math/StbDs.c
    ${TF}/Utilities/MemoryTracking/MemoryTracking.c
    ${TF}/Utilities/ThirdParty/OpenSource/bstrlib/bstrlib.c
    ${TF}/Utilities/ThirdParty/OpenSource/lz4/lz4.c
    ${TF}/Utilities/ThirdParty/OpenSource/zstd/common/debug.c
    ${TF}/Utilities/ThirdParty/OpenSource/zstd/common/entropy_common.c
    ${TF}/Utilities/ThirdParty/OpenSource/zstd/common/error_private.c
    ${TF}/Utilities/ThirdParty/OpenSource/zstd/common/fse_decompress.c
    ${TF}/Utilities/ThirdParty/OpenSource/zstd/common/pool.c
    ${TF}/Utilities/ThirdParty/OpenSource/zstd/common/threading.c
    ${TF}/Utilities/ThirdParty/OpenSource/zstd/common/xxhash.c
    ${TF}/Utilities/ThirdParty/OpenSource/zstd/common/zstd_common.c
    ${TF}/Utilities/ThirdParty/OpenSource/zstd/decompress/huf_decompress.c
    ${TF}/Utilities/ThirdParty/OpenSource/zstd/decompress/zstd_ddict.c
    ${TF}/Utilities/ThirdParty/OpenSource/zstd/decompress/zstd_decompress.c
    ${TF}/Utilities/ThirdParty/OpenSource/zstd/decompress/zstd_decompress_block.c
    ${TF}/Utilities/Threading/ThreadSystem.c
    ${TF}/Utilities/Timer.c
    ${TF}/OS/CPUConfig.cpp
    # Renderer (Direct3D 12) and resource loader
    ${TF}/Graphics/GraphicsConfig.cpp
    ${TF}/Resources/ResourceLoader/ResourceLoader.cpp
)

if(WIN32)
    if(NOT MSVC)
        message(FATAL_ERROR "The Forge D3D12 renderer requires MSVC on Windows.")
    endif()
    list(APPEND LUX_FORGE_SOURCES
        ${TF}/OS/ThirdParty/OpenSource/cpu_features/src/impl_x86_windows.c
        ${TF}/OS/Windows/WindowsFileSystem.cpp ${TF}/OS/Windows/WindowsLog.c
        ${TF}/OS/Windows/WindowsStackTraceDump.cpp ${TF}/OS/Windows/WindowsThread.c
        ${TF}/OS/Windows/WindowsTime.c
        ${TF}/Graphics/Direct3D12/Direct3D12.c ${TF}/Graphics/Direct3D12/Direct3D12_cxx.cpp
        ${TF}/Graphics/Direct3D12/Direct3D12Hooks.c ${TF}/Graphics/Direct3D12/Direct3D12Raytracing.c)
    set(LUX_FORGE_SHADER_TARGET DIRECT3D12)
    set(LUX_FORGE_GPU_DATA "${TF}/OS/Windows/pc_gpu.data")
elseif(APPLE)
    list(APPEND LUX_FORGE_SOURCES ${TF}/Utilities/FileSystem/UnixFileSystem.c)
    enable_language(OBJC OBJCXX)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64")
        set(_forge_cpu impl_aarch64_iOS.c)
    else()
        set(_forge_cpu impl_x86_macos.c)
    endif()
    list(APPEND LUX_FORGE_SOURCES
        ${TF}/OS/ThirdParty/OpenSource/cpu_features/src/${_forge_cpu}
        ${TF}/OS/Darwin/CocoaFileSystem.mm ${TF}/OS/Darwin/DarwinLog.c
        ${TF}/OS/Darwin/DarwinThread.c ${TF}/OS/Linux/LinuxTime.c
        ${TF}/Graphics/Metal/MetalRenderer.mm ${TF}/Graphics/Metal/MetalRaytracing.mm)
    set(LUX_FORGE_SHADER_TARGET MACOS)
    set(LUX_FORGE_GPU_DATA "${TF}/OS/Darwin/apple_gpu.data")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(APPEND LUX_FORGE_SOURCES ${TF}/Utilities/FileSystem/UnixFileSystem.c)
    find_package(X11 REQUIRED)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(ForgeWayland REQUIRED IMPORTED_TARGET wayland-client)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
        set(_forge_cpu impl_aarch64_linux_or_android.c)
    else()
        set(_forge_cpu impl_x86_linux_or_android.c)
    endif()
    list(APPEND LUX_FORGE_SOURCES
        ${TF}/OS/ThirdParty/OpenSource/cpu_features/src/${_forge_cpu}
        ${TF}/OS/ThirdParty/OpenSource/cpu_features/src/hwcaps.c
        ${TF}/OS/Linux/LinuxFileSystem.c ${TF}/OS/Linux/LinuxLog.c
        ${TF}/OS/Linux/LinuxThread.c ${TF}/OS/Linux/LinuxTime.c
        ${TF}/Graphics/Vulkan/Vulkan.c ${TF}/Graphics/Vulkan/Vulkan_cxx.cpp
        ${TF}/Graphics/Vulkan/VulkanRaytracing.c)
    set(LUX_FORGE_SHADER_TARGET VULKAN)
    set(LUX_FORGE_GPU_DATA "${TF}/OS/Windows/pc_gpu.data")
else()
    message(FATAL_ERROR "The Forge renderer supports Windows, Linux and macOS.")
endif()

if(NOT APPLE)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${LUX_FORGE_GPU_DATA}")
    file(READ "${LUX_FORGE_GPU_DATA}" _forge_pc_gpu_data)
    if(NOT _forge_pc_gpu_data MATCHES "(^|[\r\n])[ \t]*0[xX]10[dD][eE][ \t]*;[ \t]*0[xX]2[fF]04[ \t]*;")
        if(NOT _forge_pc_gpu_data MATCHES "\nEND_GPU_LIST;")
            message(FATAL_ERROR "The Forge PC GPU database is missing END_GPU_LIST.")
        endif()
        string(REPLACE "\nEND_GPU_LIST;"
            "\n0x10DE; 0x2F04; high; #NVIDIA; NVIDIA GeForce RTX 5070\nEND_GPU_LIST;"
            _forge_pc_gpu_data "${_forge_pc_gpu_data}")
    endif()
    set(LUX_FORGE_GPU_DATA "${LUX_FORGE_CONFIG_DIR}/pc_gpu.data")
    file(CONFIGURE OUTPUT "${LUX_FORGE_GPU_DATA}" CONTENT "${_forge_pc_gpu_data}" @ONLY NEWLINE_STYLE LF)
endif()
# The pinned resource loader transitions raw textures on its copy queue. New Vulkan
# validation rejects shader access barriers on a transfer-only queue. Use a graphics-capable
# upload queue for this renderer; keep the external checkout untouched.
file(READ "${TF}/Resources/ResourceLoader/ResourceLoader.cpp" _forge_loader)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    string(REPLACE "desc.mQueueType = QUEUE_TYPE_TRANSFER;" "desc.mQueueType = QUEUE_TYPE_GRAPHICS;"
        _forge_loader "${_forge_loader}")
endif()
# Shader hot reload is deliberately disabled in this integration. Its startup notice is
# informational; retain all other upstream warnings and errors at their original level.
string(REPLACE [[LOGF(eWARNING, "ReloadServer is DISABLED.]] [[LOGF(eINFO, "ReloadServer is DISABLED.]]
    _forge_loader "${_forge_loader}")
file(WRITE "${LUX_FORGE_CONFIG_DIR}/ResourceLoader.cpp.tmp" "${_forge_loader}")
configure_file("${LUX_FORGE_CONFIG_DIR}/ResourceLoader.cpp.tmp"
    "${LUX_FORGE_CONFIG_DIR}/ResourceLoader.cpp" COPYONLY)
list(REMOVE_ITEM LUX_FORGE_SOURCES "${TF}/Resources/ResourceLoader/ResourceLoader.cpp")
list(APPEND LUX_FORGE_SOURCES "${LUX_FORGE_CONFIG_DIR}/ResourceLoader.cpp")
if(APPLE)
    set_source_files_properties("${TF}/Graphics/GraphicsConfig.cpp"
        "${LUX_FORGE_CONFIG_DIR}/ResourceLoader.cpp" PROPERTIES LANGUAGE OBJCXX)
endif()
# Swapchain images are always 2D, including one-pixel-high windows. The pinned Vulkan
# renderer infers 1D views from height alone; preserve the requested texture dimension.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    file(READ "${TF}/Graphics/Vulkan/Vulkan.c" _forge_vulkan)
    string(REPLACE "descColor.mDepth = 1;"
        "descColor.mDepth = 1; descColor.mFlags = TEXTURE_CREATION_FLAG_FORCE_2D;"
        _forge_vulkan "${_forge_vulkan}")
    string(REPLACE [[if (pDesc->mHeight > 1)
    {
        viewType]] [[if (pDesc->mHeight > 1 || (pDesc->mFlags & TEXTURE_CREATION_FLAG_FORCE_2D))
    {
        viewType]] _forge_vulkan "${_forge_vulkan}")
    # Acceleration-structure descriptor enums are not dense. Count their real type in
    # the SRT pool without indexing by the Vulkan enum or reserving uniform descriptors.
    string(REPLACE [[const VkDescriptorType type =
                desc->mType == DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : ToVkDescriptorType(desc->mType);

            if (!poolSizeIndex[type]) //-V557
            {
                poolSizeIndex[type] = ++poolSizeCount; //-V557
            }
            outPoolSizes[poolSizeIndex[type] - 1].type = type;                     //-V557
            outPoolSizes[poolSizeIndex[type] - 1].descriptorCount += desc->mCount; //-V557]]
        [[const VkDescriptorType type = ToVkDescriptorType(desc->mType);
            uint32_t index = 0;
            while (index < poolSizeCount && outPoolSizes[index].type != type)
                ++index;
            if (index == poolSizeCount)
            {
                outPoolSizes[index].type = type;
                ++poolSizeCount;
            }
            if (type == VK_DESCRIPTOR_TYPE_SAMPLER)
                poolSizeIndex[VK_DESCRIPTOR_TYPE_SAMPLER] = index + 1;
            outPoolSizes[index].descriptorCount += desc->mCount;]]
        _forge_vulkan "${_forge_vulkan}")
    file(WRITE "${LUX_FORGE_CONFIG_DIR}/Vulkan.c.tmp" "${_forge_vulkan}")
    configure_file("${LUX_FORGE_CONFIG_DIR}/Vulkan.c.tmp"
        "${LUX_FORGE_CONFIG_DIR}/Vulkan.c" COPYONLY)
    list(REMOVE_ITEM LUX_FORGE_SOURCES "${TF}/Graphics/Vulkan/Vulkan.c")
    list(APPEND LUX_FORGE_SOURCES "${LUX_FORGE_CONFIG_DIR}/Vulkan.c")

    # A TLAS stores one geometry descriptor regardless of its instance count. The pinned
    # source indexes its inline primitive count with the instance count and corrupts memory.
    # Destroy the acceleration structure handle before releasing its backing buffer.
    file(READ "${TF}/Graphics/Vulkan/VulkanRaytracing.c" _forge_vulkan_raytracing)
    string(REPLACE "pAS->pGeometryDescs + pDesc->mBottom.mDescCount"
        "pAS->pGeometryDescs + (ACCELERATION_STRUCTURE_TYPE_BOTTOM == pDesc->mType ? pDesc->mBottom.mDescCount : 1)"
        _forge_vulkan_raytracing "${_forge_vulkan_raytracing}")
    set(_forge_destroy_as [[    vkDestroyAccelerationStructureKHR(pRaytracing->pRenderer->mVk.pDevice, pAccelerationStructure->mAccelerationStructure,
                                      GetAllocationCallbacks(VK_OBJECT_TYPE_ACCELERATION_STRUCTURE_KHR));]])
    string(REPLACE "${_forge_destroy_as}\n\n" "" _forge_vulkan_raytracing "${_forge_vulkan_raytracing}")
    string(REPLACE [[    removeBuffer(pRaytracing->pRenderer, pAccelerationStructure->pASBuffer);]]
        "${_forge_destroy_as}\n    removeBuffer(pRaytracing->pRenderer, pAccelerationStructure->pASBuffer);"
        _forge_vulkan_raytracing "${_forge_vulkan_raytracing}")
    file(CONFIGURE OUTPUT "${LUX_FORGE_CONFIG_DIR}/VulkanRaytracing.c"
        CONTENT "${_forge_vulkan_raytracing}" @ONLY NEWLINE_STYLE LF)
    list(REMOVE_ITEM LUX_FORGE_SOURCES "${TF}/Graphics/Vulkan/VulkanRaytracing.c")
    list(APPEND LUX_FORGE_SOURCES "${LUX_FORGE_CONFIG_DIR}/VulkanRaytracing.c")
endif()
if(WIN32)
    include(TheForgeD3D12)
endif()
add_library(TheForge STATIC ${LUX_FORGE_SOURCES})
set_target_properties(TheForge PROPERTIES CXX_STANDARD 17 C_STANDARD 11
    CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON FOLDER ThirdParty)
target_include_directories(TheForge PUBLIC "${LUX_FORGE_CONFIG_DIR}" "${TF}"
    PRIVATE "${TF}/Resources/ResourceLoader" "${TF}/Graphics/Vulkan" "${TF}/Graphics/Direct3D12")
target_compile_definitions(TheForge PUBLIC EXTERNAL_CONFIG_FILEPATH="LuxForgeConfig.h"
    ZSTD_DISABLE_ASM
    $<$<AND:$<PLATFORM_ID:Windows>,$<NOT:$<CONFIG:Debug>>>:ENABLE_GRAPHICS_RUNTIME_CHECK>)
target_link_libraries(TheForge PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
if(WIN32)
    target_compile_definitions(TheForge PUBLIC _WINDOWS UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE)
    target_compile_options(TheForge PRIVATE /W1 /WX- /MP /bigobj)
    target_link_libraries(TheForge PUBLIC
        "${TF_THIRD}/ags/ags_lib/lib/amd_ags_x64.lib"
        "${TF_THIRD}/nvapi/amd64/nvapi64.lib"
        "${TF_THIRD}/DirectXShaderCompiler/lib/x64/dxcompiler.lib"
        "${TF_THIRD}/winpixeventruntime/bin/WinPixEventRuntime.lib"
        d3d12 dxgi dxguid winmm wbemuuid shlwapi DbgHelp ws2_32)
elseif(APPLE)
    target_compile_options(TheForge PRIVATE -Wno-deprecated-declarations $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
    target_link_libraries(TheForge PUBLIC "-framework Metal" "-framework MetalKit"
        "-framework MetalPerformanceShaders"
        "-framework Cocoa" "-framework QuartzCore" "-framework IOKit" "-framework CoreVideo")
else()
    target_link_libraries(TheForge PUBLIC X11::X11 PkgConfig::ForgeWayland)
    target_compile_options(TheForge PRIVATE -Wno-unused-result -Wno-deprecated-declarations)
endif()
if(APPLE)
    set_source_files_properties(Engine/Renderer/Private/Forge/LuxForge.cpp PROPERTIES LANGUAGE OBJCXX)
endif()
function(lux_add_forge_renderer target)
    add_library(${target} SHARED Engine/Renderer/Private/Forge/LuxForge.cpp
        Engine/Renderer/Private/Forge/LuxRayTracing.cpp)
    set_target_properties(${target} PROPERTIES OUTPUT_NAME LuxForge DEBUG_POSTFIX ""
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    target_compile_definitions(${target} PRIVATE LUX_FORGE_BUILD)
    target_link_libraries(${target} PRIVATE TheForge)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W3 /utf-8)
    elseif(APPLE)
        target_compile_options(${target} PRIVATE -fobjc-arc)
    elseif(UNIX)
        target_link_options(${target} PRIVATE -Wl,--no-undefined)
    endif()
    if(TARGET LuxForgeDLSS)
        target_link_libraries(${target} PRIVATE LuxForgeDLSS)
    endif()
endfunction()
# D3D12 vendor and compiler runtime DLLs travel with the renderer.
if(WIN32)
    set(LUX_FORGE_RUNTIME_DLLS
        "${TF_THIRD}/ags/ags_lib/lib/amd_ags_x64.dll"
        "${TF_THIRD}/DirectXShaderCompiler/bin/x64/dxcompiler.dll"
        "${TF_THIRD}/winpixeventruntime/bin/WinPixEventRuntime.dll")
    if(EXISTS "${TF_THIRD}/DirectXShaderCompiler/bin/x64/dxil.dll")
        list(APPEND LUX_FORGE_RUNTIME_DLLS "${TF_THIRD}/DirectXShaderCompiler/bin/x64/dxil.dll")
    endif()
    set(LUX_DLSS_ROOT "${CMAKE_SOURCE_DIR}/external/LuxNvidiaDLSS" CACHE PATH "NVIDIA DLSS SDK")
    set(_lux_ngx_lib "${LUX_DLSS_ROOT}/lib/Windows_x86_64/x64")
    set(_lux_dlss_dll "${LUX_DLSS_ROOT}/lib/Windows_x86_64/rel/nvngx_dlss.dll")
    if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 8 AND NOT CMAKE_GENERATOR_PLATFORM MATCHES "ARM"
       AND EXISTS "${LUX_DLSS_ROOT}/include/nvsdk_ngx_helpers.h"
       AND EXISTS "${_lux_ngx_lib}/nvsdk_ngx_d.lib"
       AND EXISTS "${_lux_ngx_lib}/nvsdk_ngx_d_dbg.lib" AND EXISTS "${_lux_dlss_dll}")
        add_library(LuxForgeDLSS INTERFACE)
        target_compile_definitions(LuxForgeDLSS INTERFACE LUX_FORGE_NVIDIA_DLSS)
        target_include_directories(LuxForgeDLSS SYSTEM INTERFACE "${LUX_DLSS_ROOT}/include")
        target_link_libraries(LuxForgeDLSS INTERFACE debug "${_lux_ngx_lib}/nvsdk_ngx_d_dbg.lib"
            optimized "${_lux_ngx_lib}/nvsdk_ngx_d.lib")
        list(APPEND LUX_FORGE_RUNTIME_DLLS "${_lux_dlss_dll}")
        if(EXISTS "${LUX_DLSS_ROOT}/LICENSE.txt")
            install(FILES "${LUX_DLSS_ROOT}/LICENSE.txt" DESTINATION share/LuxEngine/licenses
                RENAME NVIDIA-DLSS.txt)
        endif()
        message(STATUS "LuxForge D3D12 NVIDIA DLSS SDK: ${LUX_DLSS_ROOT}")
    endif()
    set(LUX_FORGE_RUNTIME_DLL_NAMES)
    foreach(dll IN LISTS LUX_FORGE_RUNTIME_DLLS)
        get_filename_component(_lux_dll_name "${dll}" NAME)
        list(APPEND LUX_FORGE_RUNTIME_DLL_NAMES "${_lux_dll_name}")
    endforeach()
    install(FILES ${LUX_FORGE_RUNTIME_DLLS} DESTINATION bin)
endif()
lux_add_forge_renderer(LuxForge)
if(WIN32)
    add_custom_command(TARGET LuxForge POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${LUX_FORGE_RUNTIME_DLLS} "$<TARGET_FILE_DIR:LuxForge>"
        VERBATIM)
endif()
# FSL compiles to the native shader language for the selected OS.
set(LUX_FORGE_SHADER_DIR "${CMAKE_SOURCE_DIR}/Engine/Renderer/Private/Forge/Shaders")
file(GLOB LUX_FORGE_SHADER_SOURCES CONFIGURE_DEPENDS "${LUX_FORGE_SHADER_DIR}/*.fsl"
    "${LUX_FORGE_SHADER_DIR}/*.h" "${LUX_FORGE_SHADER_DIR}/*.list")
set(_forge_shader_env)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_program(LUX_FORGE_GLSLANG glslangValidator REQUIRED)
    get_filename_component(_forge_compiler_dir "${LUX_FORGE_GLSLANG}" DIRECTORY)
    list(APPEND _forge_shader_env "FSL_COMPILER_VK=${_forge_compiler_dir}" "FSL_COMPILER_LINUX_VK=${_forge_compiler_dir}")
elseif(WIN32)
    list(APPEND _forge_shader_env "FSL_COMPILER_DXC=${TF_THIRD}/DirectXShaderCompiler/bin/x64")
endif()
file(GLOB_RECURSE _forge_shader_support CONFIGURE_DEPENDS LIST_DIRECTORIES FALSE
    "${TF}/Graphics/FSL/*.h" "${TF}/Tools/ForgeShadingLanguage/*.py")
if(WIN32)
    file(GLOB _forge_dxc_support CONFIGURE_DEPENDS
        "${TF_THIRD}/DirectXShaderCompiler/bin/x64/*.exe"
        "${TF_THIRD}/DirectXShaderCompiler/bin/x64/*.dll")
    list(APPEND _forge_shader_support ${_forge_dxc_support}
        "${TF}/Utilities/ThirdParty/OpenSource/mcpp/bin/mcpp.exe")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(APPEND _forge_shader_support "${LUX_FORGE_GLSLANG}")
endif()
set(_forge_shader_script "${CMAKE_CURRENT_LIST_DIR}/BuildForgeShaders.cmake")
set(_forge_shader_arguments
    "-Dwork=${CMAKE_BINARY_DIR}/forge"
    "-Dplatform=${LUX_FORGE_SHADER_TARGET}"
    "-Dpython=${Python3_EXECUTABLE}"
    "-Dfsl=${TF}/Tools/ForgeShadingLanguage/fsl.py"
    "-Dshader_list=${LUX_FORGE_SHADER_DIR}/LuxForgeShaders.list"
    "-Dinclude_dir=${TF}/Graphics/FSL")
set(LUX_FORGE_SHADER_STAMP "${CMAKE_BINARY_DIR}/forge/shaders.stamp")
add_custom_command(OUTPUT "${LUX_FORGE_SHADER_STAMP}"
    COMMAND ${CMAKE_COMMAND} ${_forge_shader_arguments}
        "-Dcompiler_env=${_forge_shader_env}" -Dforce=ON -P "${_forge_shader_script}"
    DEPENDS ${LUX_FORGE_SHADER_SOURCES} ${_forge_shader_support} "${_forge_shader_script}"
        "${CMAKE_CURRENT_LIST_FILE}" "${Python3_EXECUTABLE}" VERBATIM)
# Stage updated shader binaries even when a shader-only edit does not relink LuxForge.
add_custom_target(LuxForgeShaders
    COMMAND ${CMAKE_COMMAND} ${_forge_shader_arguments}
        "-Dcompiler_env=${_forge_shader_env}" -P "${_forge_shader_script}"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_BINARY_DIR}/forge/shaders/bin/${LUX_FORGE_SHADER_TARGET}"
        "$<TARGET_FILE_DIR:LuxForge>/${LUX_FORGE_SHADER_TARGET}"
    DEPENDS "${LUX_FORGE_SHADER_STAMP}" VERBATIM)
add_custom_target(LuxForgeGpuData
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:LuxForge>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${LUX_FORGE_GPU_DATA}" "$<TARGET_FILE_DIR:LuxForge>/gpu.data"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/Engine/Renderer/Private/Forge/gpu.cfg" "$<TARGET_FILE_DIR:LuxForge>/gpu.cfg"
    DEPENDS "${LUX_FORGE_GPU_DATA}" VERBATIM)
add_dependencies(LuxForge LuxForgeShaders LuxForgeGpuData)
install(TARGETS LuxForge RUNTIME DESTINATION bin LIBRARY DESTINATION bin)
install(DIRECTORY "${CMAKE_BINARY_DIR}/forge/shaders/bin/${LUX_FORGE_SHADER_TARGET}" DESTINATION bin)
install(FILES "${LUX_FORGE_GPU_DATA}" DESTINATION bin RENAME gpu.data)
add_dependencies(LuxRuntimeFiles LuxForge)

if(LUX_BUILD_TESTS)
    lux_add_forge_renderer(LuxForgeTesting)
    target_compile_definitions(LuxForgeTesting PRIVATE LUX_FORGE_TESTING)
    set(_forge_test_dir "${CMAKE_BINARY_DIR}/forge-tests")
    foreach(target IN ITEMS LuxForgeTesting LuxForgeBackendTests LuxForgeInitializationTests)
        if(NOT TARGET ${target})
            continue()
        endif()
        foreach(kind IN ITEMS RUNTIME LIBRARY ARCHIVE)
            set_target_properties(${target} PROPERTIES ${kind}_OUTPUT_DIRECTORY "${_forge_test_dir}/bin")
            foreach(config IN LISTS CMAKE_CONFIGURATION_TYPES)
                string(TOUPPER "${config}" upper)
                set_target_properties(${target} PROPERTIES
                    ${kind}_OUTPUT_DIRECTORY_${upper} "${_forge_test_dir}/bin/${config}")
            endforeach()
        endforeach()
    endforeach()

    set(_forge_test_files "$<TARGET_FILE_DIR:LuxForge>/gpu.data" "$<TARGET_FILE_DIR:LuxForge>/gpu.cfg"
        ${LUX_FORGE_RUNTIME_DLLS})
    foreach(dependency IN ITEMS LuxEngine SDL3::SDL3 Jolt::Jolt)
        get_target_property(kind ${dependency} TYPE)
        if(kind STREQUAL "SHARED_LIBRARY")
            list(APPEND _forge_test_files "$<TARGET_FILE:${dependency}>")
        endif()
    endforeach()
    add_custom_target(LuxForgeTestFiles
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:LuxForgeTesting>"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${_forge_test_files} "$<TARGET_FILE_DIR:LuxForgeTesting>"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "$<TARGET_FILE_DIR:LuxForge>/${LUX_FORGE_SHADER_TARGET}"
            "$<TARGET_FILE_DIR:LuxForgeTesting>/${LUX_FORGE_SHADER_TARGET}"
        VERBATIM)
    add_dependencies(LuxForgeTestFiles LuxForgeShaders LuxForgeGpuData)
    add_dependencies(LuxForgeTesting LuxForgeTestFiles)
    add_dependencies(LuxForgeBackendTests LuxForgeTesting)
    if(WIN32)
        add_dependencies(LuxForgeInitializationTests LuxForgeTesting)
    endif()
endif()

install(FILES "${CMAKE_SOURCE_DIR}/Engine/Renderer/Private/Forge/gpu.cfg" DESTINATION bin)

install(DIRECTORY "${CMAKE_BINARY_DIR}/forge/shaders/bin/" DESTINATION share/LuxEngine/shaders)
install(FILES "${LUX_FORGE_GPU_DATA}" DESTINATION share/LuxEngine/renderer RENAME gpu.data)
install(FILES "${CMAKE_SOURCE_DIR}/Engine/Renderer/Private/Forge/gpu.cfg" DESTINATION share/LuxEngine/renderer)
