# xrEngine: the engine proper (device, console, level loading, Lua glue). The Windows project is the application
# (xrEngine.exe); here it is a static library and the app target comes from the platform shell (src/Platform/Apple) at M1
# integration. Source list: src/xrEngine/xrEngine.vcxproj. Owners: engine-core (this file, everything under src/xrEngine
# except the input and media files below) and engine-input (cmake/targets/xrEngine_input.cmake, see the end).
# Opt-in: -DANOMALY_BUILD_XRENGINE=ON (or ANOMALY_BUILD_ALL_MODULES). Documented in docs/ios-port/XRENGINE.md.
anomaly_module_begin(xrEngine "engine core")

# Discord Rich Presence needs the Discord Game SDK (a Windows/macOS dylib, absent on iOS) and ICU. Off by default; the
# game keeps linking against the stubs in x_ray.cpp (discord_gameinfo, updateDiscordPresence, xr_ToUTF8).
option(ANOMALY_XRENGINE_DISCORD "Compile the Discord Rich Presence glue into xrEngine" OFF)

set(xrengine_exclude
    "text_console"          # Win32 console window (dedicated server only)
)
if(NOT ANOMALY_XRENGINE_DISCORD)
    list(APPEND xrengine_exclude "3rd party/discord/")
endif()

# Files owned by the engine-input session (Xr_input.cpp, IInputReceiver.cpp, line_edit_control.cpp, edit_actions.cpp,
# imgui_base_input.cpp, MonitorList.cpp, xrTheora_*, GIFResource.cpp, tntQAVI.cpp, xr_input_xinput.cpp). They are written
# against DirectInput, VFW and the Win32 monitor API and do not compile on Apple until that session's port lands; it
# announces itself with src/xrEngine/xr_input_sdl.cpp. Until then they are left out, so the library builds and the
# symbols they define show up as missing in tools/xrengine_smoke.
if(EXISTS "${ANOMALY_SRC_DIR}/xrEngine/xr_input_sdl.cpp")
    set(XRENGINE_INPUT_PORTED ON)
else()
    set(XRENGINE_INPUT_PORTED OFF)
    list(APPEND xrengine_exclude
        "xr_input\\.cpp" "iinputreceiver\\.cpp" "line_edit_control\\.cpp" "edit_actions\\.cpp" "imgui_base_input\\.cpp"
        "monitorlist\\.cpp" "tntqavi\\.cpp" "xr_input_xinput\\.cpp"
    )
endif()

anomaly_vcxproj_sources(xrengine_sources "${ANOMALY_SRC_DIR}/xrEngine/xrEngine.vcxproj" EXCLUDE ${xrengine_exclude})

# The Apple window layer and entry point (xr_window.h, xr_engine_app.h), and stand-ins for the Windows-only add-ons.
list(APPEND xrengine_sources
    "${ANOMALY_SRC_DIR}/xrEngine/xr_window_sdl.cpp"
    "${ANOMALY_SRC_DIR}/xrEngine/xr_platform_stubs_apple.cpp"
    "${ANOMALY_SRC_DIR}/xrEngine/xr_graphics_profile.cpp"
)

# RayLink game-layer additions (M3-B, groups R4/R5 of docs/m0-diff-map.md). Behind RAYLINK_GAME (declared with the
# same meaning in src/xrCore/CMakeLists.txt) so the single-player build is untouched. Only what compiles today goes
# into the target: coop_steam_process.cpp (dlopen Steam flat API), coop_host_console.cpp (POSIX terminal console),
# srv/coop_server_process.cpp (all its hooks landed: g_coop_dedicated, Core.ParamsData, Debug.set_silent_fatal,
# psSoundSilent) and, since M3-E (the loader is dlopen: bundle Contents/Frameworks, ~/Library/Application Support/
# RenderDoc, /usr/local/lib), renderdoc_integration.cpp.
# Staged but NOT compiled: EngineThreading.cpp (b73 profiling macros PROF_THREAD/PROF_EVENT, CEffect_Rain::UpdateItems,
# ISpatialShared/STYPE_PARTICLE/STYPE_RENDERABLESHADOW — the ISpatial refactor and Rain.h hook are M1-A items).
# Header-only R5 files (coop_process.h,
# sheduler_viewers.h, cursor_policy.h, font_family_rules.h, ui_size_policy.h,
# coop_motion_library.h, renderdoc_*.h, srv/coop_host_console.h) reach consumers through include paths.
if(RAYLINK_GAME)
    list(APPEND xrengine_sources
        "${ANOMALY_SRC_DIR}/xrEngine/hostplay/coop_steam_process.cpp"
        "${ANOMALY_SRC_DIR}/xrEngine/srv/coop_host_console.cpp"
        "${ANOMALY_SRC_DIR}/xrEngine/srv/coop_server_process.cpp"
        "${ANOMALY_SRC_DIR}/xrEngine/renderdoc_integration.cpp"
        # mt_Scheduler/mt_SchedulerRT flag definitions while the real EngineThreading.cpp (b73
        # mt-scheduler) is staged behind the R7/ISpatial refactor.
        "${ANOMALY_SRC_DIR}/xrEngine/platform/mt_scheduler_compat.cpp"
    )
    # Staged again: EngineThreading.cpp is real b73 threading — ISpatialShared spatial hand-off,
    # CSheduler::UpdateDeferred/UpdateFinalize, CCustomHUD::OnFrameMT, CEffect_Rain::UpdateItems,
    # STYPE_PARTICLE/RENDERABLESHADOW. All are the b73 scheduler/ISpatial refactor (R7/M1-A merge).
    # mt_Scheduler/mt_SchedulerRT (the only symbols consumers need today) live in
    # platform/mt_scheduler_compat.cpp until then.
endif()

# Third-party code xrEngine compiles itself (the Windows solution has imgui.vcxproj and giflib.vcxproj). Dear ImGui
# without its DX9/DX10 backends: the renderer draws it through the stock DX11 backend, which runs on the Metal shim. imconfig.h routes IM_ASSERT to the engine log, so it takes the
# engine include configuration.
anomaly_vcxproj_sources(imgui_sources "${ANOMALY_SRC_DIR}/3rd party/imgui/imgui.vcxproj" EXCLUDE "backends/imgui_impl_dx9" "backends/imgui_impl_dx10")
anomaly_add_module(xrImGui SOURCES ${imgui_sources} INCLUDE_DIRS "${ANOMALY_SRC_DIR}/3rd party/imgui")
anomaly_vcxproj_sources(giflib_sources "${ANOMALY_SRC_DIR}/3rd party/giflib/giflib.vcxproj")
anomaly_add_module(giflib SOURCES ${giflib_sources} INCLUDE_DIRS "${ANOMALY_SRC_DIR}/3rd party/giflib")

set(xrengine_defines STATIC_RENDERER_R4 ENGINE_BUILD AL_LIBTYPE_STATIC)
if(ANOMALY_XRENGINE_DISCORD)
    list(APPEND xrengine_defines ANOMALY_XRENGINE_DISCORD)
endif()

anomaly_add_module(xrEngine
    SOURCES ${xrengine_sources}
    INCLUDE_DIRS
        "${ANOMALY_SRC_DIR}/xrEngine"
        "${ANOMALY_SRC_DIR}/3rd party/imgui"
        "${ANOMALY_SRC_DIR}/3rd party/giflib"
        "${ANOMALY_SRC_DIR}/xrCoop"     # coop_*_rules.h, coop_line_writer.h (srv console, M3-B)
    DEFINES ${xrengine_defines}
    LINK luabind Anomaly::Lua OpenAL::OpenAL Vorbis::vorbis Ogg::ogg Theora::theora
         xrAPI xrCDB xrSound xrNetServer xrParticles xrPhysics xrXMLParser lua_extensions
         xrImGui giflib anomaly_apple_shell metal_d3d11
)

# Fragment of the engine-input session: it extends the xrEngine target (target_sources/target_link_libraries) from
# cmake/targets/xrEngine_input.cmake, which the root CMakeLists includes after this file.

# tools/xrengine_smoke (the macOS smoke test: engine init through the Apple shell, the SDL3 window) is added from the root
# CMakeLists.txt, after every module file has run: it links the modules that exist and stubs the others.
