# xrCore: the engine's foundation library (file system, memory, math, logging, ini files, threads).
# Static library for macOS/iOS. Windows keeps building xrCore.vcxproj from engine-vs2022.sln.

set(XR_SRC_DIR "${PROJECT_SOURCE_DIR}/src")

# RayLink game-layer additions (M3-B, groups R4/R6/R5 of docs/m0-diff-map.md). The RayLink utils ride the
# RAYLINK_GAME flag (the network core has RAYLINK_COOP); OFF keeps the single-player build byte-identical.
# Since M3-E the Core.ParamsData hook has merged and xrParams.cpp compiles (it was staged per M3-B).
option(RAYLINK_GAME "Build the RayLink game-layer additions (xrCore/xrEngine R4/R5/R6 files)" OFF)

set(XRCORE_SOURCES
    _compressed_normal.cpp
    _math.cpp
    _sphere.cpp
    _std_extensions.cpp
    clsid.cpp
    cpuid.cpp
    crc32.cpp
    dump_string.cpp
    file_stream_reader.cpp
    FileSystem.cpp
    FS.cpp
    FTimer.cpp
    LocatorAPI.cpp
    LocatorAPI_auth.cpp
    LocatorAPI_defs.cpp
    Lock.cpp
    log.cpp
    LzHuf.cpp
    lzo_compressor.cpp
    memory_allocation_stats.cpp
    memory_monitor.cpp
    memory_usage.cpp
    mezz_stringbuffer.cpp
    Model.cpp
    NET_utils.cpp
    os_clipboard.cpp
    ppmd_compressor.cpp
    rt_compressor.cpp
    rt_compressor9.cpp
    rt_lzo1x_1.cpp
    rt_lzo1x_9x.cpp
    rt_lzo1x_d1.cpp
    rt_lzo1x_d2.cpp
    rt_lzo1x_d3.cpp
    rt_lzo_init.cpp
    ScopeLock.cpp
    ShaderSourceCRC.cpp
    stdafx.cpp
    stream_reader.cpp
    string_concatenations.cpp
    xr_shared.cpp
    xr_trims.cpp
    Xr_ini.cpp
    xrCore.cpp
    xrMemory.cpp
    xrMemory_align.cpp
    xrMemory_debug.cpp
    xrMemory_POOL.cpp
    xrMemory_pso_Copy.cpp
    xrMemory_pso_Fill.cpp
    xrMemory_pso_Fill32.cpp
    xrsharedmem.cpp
    xrstring.cpp
    xrSyncronize.cpp

    # Apple replacements for the Win32-only parts (see src/Common/Platform.h)
    Platform/PlatformApple.cpp
    Platform/xrDebug_posix.cpp
    Platform/xrMemory_apple.cpp
    Platform/xrCore_defaults_apple.cpp
)
# R6: RayLink core utils. The Core.ParamsData hook merged (M3-E: xrCore.h member + xr_bitsetflags +
# the xrParams::LoadParams call in xrCore.cpp), so xrParams.cpp compiles and is no longer staged.
# xrParams.cpp is NOT behind the RAYLINK_GAME flag: the Core.ParamsData hooks in xrCore.h are always
# compiled (M3-E) and reference the xrParams definitions (review: OFF-сборка самодостаточна).
list(APPEND XRCORE_SOURCES
    xrParams.cpp
)
if(RAYLINK_GAME)
    # The rest of R6 (DateTime.cpp) gates with the coop game layer. The R4 version headers
    # (raylink_version.h, raylink_build.h) are header-only and reach their consumers through
    # include paths, no source list changes.
    list(APPEND XRCORE_SOURCES
        DateTime.cpp
    )
endif()
if(ANOMALY_WEB)
    # WebAssembly: PlatformApple.cpp and xrDebug_posix.cpp are POSIX apart from the Apple calls the web files below replace;
    # xrMemory_apple.cpp is Apple's realloc front end, xrCore_defaults_apple.cpp is shared. docs/web-port/WASM-BUILD.md
    list(APPEND XRCORE_SOURCES
        Platform/PlatformWeb.cpp
        Platform/xrThreadPool_web.cpp
    )
    set(ANOMALY_WEB_TASK_THREADS 4 CACHE STRING "Threads of the xr_task_group / xr_parallel_for pool that replaces GCD (Platform/xrThreadPool_web.h)")
endif()

add_library(xrCore STATIC ${XRCORE_SOURCES})
add_library(Anomaly::xrCore ALIAS xrCore)

# 'src' makes "Common/Platform.h" resolve; "3rd party" has fastdelegate and robin_hood. Do NOT add
# src/xrCore as an include directory: it has _types.h, _math.h, ... which would shadow Apple SDK headers
# such as <_types.h>. Dependents include xrCore headers as "../xrCore/xxx.h".
target_include_directories(xrCore PUBLIC
    "${XR_SRC_DIR}"
    "${XR_SRC_DIR}/3rd party"
    "${XR_SRC_DIR}/Include"
)

target_compile_definitions(xrCore PUBLIC
    PURE_ALLOC          # same as the Windows build: x-ray's own allocator front end
    XRCORE_EXPORTS      # XRCORE_API stays empty; this is a static library
)

# The shipped Release configuration leaves DEBUG undefined (MASTER_GOLD); match it by default.
option(ANOMALY_ENGINE_DEBUG "Define DEBUG for the engine (VERIFY, memory debugging, extra logging)" OFF)
if(ANOMALY_ENGINE_DEBUG)
    target_compile_definitions(xrCore PUBLIC DEBUG _DEBUG)
endif()

target_compile_options(xrCore PUBLIC
    -fno-strict-aliasing            # the engine type-puns through pointers all over the place
    -fno-delete-null-pointer-checks
    -fdelayed-template-parsing      # MSVC parses template bodies at instantiation; the headers rely on that
    -fno-operator-names             # `or`, `and`, `not` are used as identifiers (Flags::or)
    -ffp-contract=off               # keep float results identical to the MSVC build where possible
    -Wno-unknown-pragmas            # #pragma warning / hdrstop / comment
    -Wno-register                   # LZO and PPMd use the register keyword
    -Wno-ignored-attributes
    -Wno-microsoft-include
)
target_compile_options(xrCore PRIVATE
    -Wno-deprecated-declarations
    -Wno-deprecated-register
    -Wno-writable-strings
    -Wno-c++11-narrowing
    -Wno-invalid-offsetof
    -Wno-switch
    -Wno-return-type
    -Wno-pragma-pack
    -Wno-unused-value
    -Wno-address-of-temporary
    -Wno-dangling-else
)

if(ANOMALY_WEB)
    target_compile_definitions(xrCore PUBLIC XR_WEB_TASK_THREADS=${ANOMALY_WEB_TASK_THREADS})
endif()

find_package(Threads REQUIRED)
target_link_libraries(xrCore PUBLIC Threads::Threads)
if(APPLE)
    target_link_libraries(xrCore PUBLIC "-framework Foundation" "-framework CoreFoundation")
endif()
