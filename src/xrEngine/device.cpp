#include "stdafx.h"
#include "../xrCDB/frustum.h"
#include "xr_ioconsole.h"
#include "xr_input.h"
#include "../xrCore/profiler.h"

#pragma warning(disable:4995)
// mmsystem.h
#define MMNOSOUND
#define MMNOMIDI
#define MMNOAUX
#define MMNOMIXER
#define MMNOJOY
#include <mmsystem.h>
// d3dx9.h
#include <d3dx9.h>
#pragma warning(default:4995)

#include "x_ray.h"
#ifdef XR_USE_DISCORD
# include "discord\discord.h"
#endif
#include "render.h"
#include <chrono>

// Anomaly Coop (M3-C, R3): the freeze watcher, the continual clock, the cursor policy, the render-doc poller
#include "cursor_policy.h" // Anomaly Coop: free cursor in windowed menus
#include "../xrCoop/coop_continual_clock.h" // Anomaly Coop
#include "../xrCoop/coop_device_stalls.h" // coop: the lines of a main thread that stands still in the device's work
#include "../xrCoop/coop_device_rules.h" // coop: pauses_at_start, the start pause of a single player level
#include "renderdoc_integration.h"
// coop: release collected sounds at the frame join. apple (M3-C, R3): script_sound_deferred.h comes with the xrGame
// coop port (R2, another session); until it lands this file compiles without the drain calls.
#if __has_include("../../xrGame/script_sound_deferred.h")
#include "../../xrGame/script_sound_deferred.h"
#define XR_ENGINE_HAS_SCRIPT_SOUND_DEFERRED 1
#endif

// must be defined before include of FS_impl.h
#define INCLUDE_FROM_ENGINE
#include "../xrCore/FS_impl.h"

#ifdef INGAME_EDITOR
# include "../include/editor/ide.hpp"
# include "engine_impl.hpp"
#endif // #ifdef INGAME_EDITOR

#include "xrSash.h"
#include "igame_persistent.h"
#include "shader_bus.h"

extern u32 g_screenmode; // Anomaly Coop: used by the pause at the start (End), as in b73 (declared below too)

#pragma comment( lib, "d3dx9.lib" )

ENGINE_API CRenderDevice Device;
ENGINE_API CLoadScreenRenderer load_screen_renderer;
ENGINE_API CRenderDevice* DevicePtr = nullptr;


ENGINE_API BOOL g_bRendering = FALSE;

BOOL g_bLoaded = FALSE;
ref_light precache_light = 0;

BOOL psLua_ParallelGC = TRUE;
BOOL psLua_ParallelGC_debug = FALSE;
int psLua_ParallelGC_CallAmount = 25;

#ifdef XR_USE_DISCORD
extern discord::Core* discord_core;
extern bool use_discord;
#endif

extern Fvector4 ps_ssfx_grass_interactive;

#ifdef ECO_RENDER
std::chrono::high_resolution_clock::time_point tlastf = std::chrono::high_resolution_clock::now(), tcurrentf = std::
	                                               chrono::high_resolution_clock::now();
std::chrono::duration<float> time_span;
ENGINE_API float refresh_rate = 0;
#endif // ECO_RENDER

BOOL CRenderDevice::Begin()
{
	PROF_EVENT();

#ifndef DEDICATED_SERVER
	if (g_dedicated_server)
		return FALSE; // Anomaly Coop: a map server draws nothing: no seqRender, no End, no Present, no device state to ask

	switch (m_pRender->GetDeviceState())
	{
	case IRenderDeviceRender::dsOK:
		break;

	case IRenderDeviceRender::dsLost:
		// If the device was lost, do not render until we get it back
		Sleep(33);
		return FALSE;
		break;

	case IRenderDeviceRender::dsNeedReset:
		// Check if the device is ready to be reset
		Reset();
		break;

	default:
		R_ASSERT(0);
	}

	m_pRender->Begin();

	FPU::m24r();
	g_bRendering = TRUE;
#endif
	return TRUE;
}

void CRenderDevice::Clear()
{
	m_pRender->Clear();
}

extern void CheckPrivilegySlowdown();


void CRenderDevice::End(void)
{
	PROF_EVENT();

#ifndef DEDICATED_SERVER


#ifdef INGAME_EDITOR
    bool load_finished = false;
#endif // #ifdef INGAME_EDITOR
	if (dwPrecacheFrame)
	{
		::Sound->set_master_volume(0.f);
		dwPrecacheFrame--;

		if (!dwPrecacheFrame)
		{
#ifdef INGAME_EDITOR
            load_finished = true;
#endif // #ifdef INGAME_EDITOR

			m_pRender->updateGamma();

			if (precache_light)
			{
				precache_light->set_active(false);
				precache_light.destroy();
			}
			::Sound->set_master_volume(1.f);

			m_pRender->ResourcesDestroyNecessaryTextures();

			Msg("* [x-ray]: Handled Necessary Textures Destruction");
			Memory.mem_compact();
			Msg("* MEMORY USAGE: %lld K", Memory.mem_usage() / 1024);
			Msg("* End of synchronization A[%d] R[%d]", b_is_Active, b_is_Ready);

#ifdef FIND_CHUNK_BENCHMARK_ENABLE
            g_find_chunk_counter.flush();
#endif // FIND_CHUNK_BENCHMARK_ENABLE

			CheckPrivilegySlowdown();

			if (g_pGamePersistent->GameType() == 1) //haCk
			{
#ifdef XR_PLATFORM_APPLE
				// b73's rule (coop_device_rules.h), not the bare !b_is_Active: g_always_active keeps the start
				// running without the focus, as OnWM_Activate does (not in fullscreen, g_screenmode 2)
				if (coop::device::pauses_at_start(true, b_is_Active, psDeviceFlags2.test(rsAlwaysActive) != 0,
				        static_cast<int>(g_screenmode)))
					Pause(TRUE, TRUE, TRUE, "application start");
#else
				WINDOWINFO wi;
				GetWindowInfo(m_hWnd, &wi);
				// Anomaly Coop: g_always_active keeps it running here as in OnWM_Activate (b57j sp_smoke, coop_device_rules.h)
				if (coop::device::pauses_at_start(true, wi.dwWindowStatus == WS_ACTIVECAPTION, psDeviceFlags2.test(rsAlwaysActive) != 0,
				        static_cast<int>(g_screenmode)))
					Pause(TRUE, TRUE, TRUE, "application start");
#endif
			}
		}
	}

	g_bRendering = FALSE;
	// end scene
	// Present goes here, so call OA Frame end.
	if (g_SASH.IsBenchmarkRunning())
		g_SASH.DisplayFrame(Device.fTimeGlobal);
	m_pRender->End();

# ifdef INGAME_EDITOR
    if (load_finished && m_editor)
        m_editor->on_load_finished();
# endif // #ifdef INGAME_EDITOR
#endif
}


std::atomic<u32> mt_Thread_marker{0x12345678}; // written by the secondary thread, read by the primary one

void mt_Thread(void* ptr)
{
	auto& device = *static_cast<CRenderDevice*>(ptr);
	while (true)
	{
		PROF_EVENT();

		START_PROFILE("Wait for device");
		// waiting for Device permission to execute
		device.mt_csEnter.Enter();

		if (device.mt_bMustExit.load(std::memory_order_acquire))
		{
			PROF_EVENT("Must exit");

			device.mt_bMustExit.store(FALSE, std::memory_order_release); // Important!!!
			device.mt_csEnter.Leave(); // Important!!!
			return;
		}
		// we has granted permission to execute
		mt_Thread_marker = device.dwFrame;
		STOP_PROFILE;

		START_PROFILE("Process seqParallel");
		for (u32 pit = 0; pit < device.seqParallel.size(); pit++)
			device.seqParallel[pit]();
		device.seqParallel.clear_not_free();
		STOP_PROFILE;

		START_PROFILE("Process seqFrameMT");
		device.seqFrameMT.Process(rp_Frame);
		STOP_PROFILE;

		// demonized: While Renderer prepares frame and GPU renders it, use time opportunity to repeatedly call Lua GC with small step value
		// Reduces stutters since less work will be done in main GC step or no work at all
		{
			PROF_EVENT("seqLuaGC");
			if (psLua_ParallelGC && Device.LuaGC)
			{
#ifdef XR_ENGINE_HAS_SCRIPT_SOUND_DEFERRED
				// coop: only these GC steps may overlap the sound update: the sounds they destroy are collected and
				// released at the frame join (b73 EngineThreading.cpp: the same scope around its GC lambda)
				script_sound_deferred::ParallelGCScope gc_scope;
#endif
				// Do at least once
				do
				{
					Device.LuaGCCount++;
					if (Device.LuaGC() == 1) // 1 informs that GC cycle is complete
					{
						Device.LuaGCDone = true;
						break;
					}

				} while (Device.isRendering && Device.LuaGCCount < psLua_ParallelGC_CallAmount);
			}
		}

		START_PROFILE("Synchronization");
		// now we give control to device - signals that we are ended our work
		device.mt_csEnter.Leave();
		// waits for device signal to continue - to start again
		device.mt_csLeave.Enter();
		// returns sync signal to device
		device.mt_csLeave.Leave();
		STOP_PROFILE;
	}
}

#include "igame_level.h"

void CRenderDevice::PreCache(u32 amount, bool b_draw_loadscreen, bool b_wait_user_input)
{
#ifdef DEDICATED_SERVER
    amount = 0;
#else
	if (m_pRender->GetForceGPU_REF() || g_dedicated_server) // Anomaly Coop: End() counts these frames down, a map server has no End()
		amount = 0;
#endif

	dwPrecacheFrame = dwPrecacheTotal = amount;
	if (amount && !precache_light && g_pGameLevel && g_loading_events.empty())
	{
		precache_light = ::Render->light_create();
		precache_light->set_shadow(false);
		precache_light->set_position(vCameraPosition);
		precache_light->set_color(255, 255, 255);
		precache_light->set_range(5.0f);
		precache_light->set_active(true);
	}

	if (amount && b_draw_loadscreen && !load_screen_renderer.b_registered)
	{
		load_screen_renderer.start(b_wait_user_input);
	}
}

int g_svDedicateServerUpdateReate = 100;

ENGINE_API xr_list<LOADING_EVENT> g_loading_events;

extern bool IsMainMenuActive(); //ECO_RENDER add

static HMONITOR g_StartupMonitor = NULL;

#include "MonitorList.h"

static void InitMonitor()
{
	if (g_StartupMonitor)
		return;

	HMONITOR chosen = ResolveSelectedMonitor();
	if (chosen)
	{
		MONITORINFO mi;
		mi.cbSize = sizeof(mi);
		if (GetMonitorInfoA(chosen, &mi))
		{
			g_StartupMonitor = chosen;
			return;
		}
		Msg("! vid_monitor: resolved handle is invalid, using Auto");
	}

#ifdef XR_PLATFORM_APPLE
	// the window's display once it exists, the primary one before
	g_StartupMonitor = xr_monitor_from_display(xr_window::CurrentDisplay());
#else
	POINT cursorPos;
	GetCursorPos(&cursorPos);
	g_StartupMonitor = MonitorFromPoint(cursorPos, MONITOR_DEFAULTTOPRIMARY);
#endif
}

ENGINE_API void ResetStartupMonitor()
{
	g_StartupMonitor = NULL;
}

ENGINE_API void SetStartupMonitor(HMONITOR h)
{
	g_StartupMonitor = h;
}

ENGINE_API HMONITOR GetStartupMonitor()
{
	InitMonitor();
	return g_StartupMonitor;
}

void GetMonitorResolution(u32& horizontal, u32& vertical)
{
	InitMonitor();

	MONITORINFO mi;
	mi.cbSize = sizeof(mi);
	if (GetMonitorInfoA(g_StartupMonitor, &mi))
	{
		horizontal = mi.rcMonitor.right - mi.rcMonitor.left;
		vertical = mi.rcMonitor.bottom - mi.rcMonitor.top;
	}
	else
	{
#ifdef XR_PLATFORM_APPLE
		horizontal = 1920;
		vertical = 1080;
#else
		RECT desktop;
		const HWND hDesktop = GetDesktopWindow();
		GetWindowRect(hDesktop, &desktop);
		horizontal = desktop.right - desktop.left;
		vertical = desktop.bottom - desktop.top;
#endif
	}
}

void GetMonitorPosition(int& x, int& y)
{
	InitMonitor();

	MONITORINFO mi;
	mi.cbSize = sizeof(mi);
	if (GetMonitorInfoA(g_StartupMonitor, &mi))
	{
		x = mi.rcMonitor.left;
		y = mi.rcMonitor.top;
	}
	else
	{
		x = 0;
		y = 0;
	}
}

float GetMonitorRefresh()
{
#ifdef XR_PLATFORM_APPLE
	return 1.f / xr_window::DisplayRefreshHz(xr_display_from_monitor(g_StartupMonitor));
#else
	DEVMODE lpDevMode;
	memset(&lpDevMode, 0, sizeof(DEVMODE));
	lpDevMode.dmSize = sizeof(DEVMODE);
	lpDevMode.dmDriverExtra = 0;

	if (EnumDisplaySettings(NULL, ENUM_CURRENT_SETTINGS, &lpDevMode) == 0)
	{
		return 1.f / 60.f;
	}
	else
		return 1.f / lpDevMode.dmDisplayFrequency;
#endif
}

extern int ps_framelimiter;
extern u32 g_screenmode;

// The freeze watchdog flushes the (buffered) log when the primary thread has not come round for a while, so the log shows where a
// hang is. It is stopped by RunEnd() before the core and the log are torn down: it used to run for the life of the process and flush
// into a file system that Core._destroy() was freeing.
static std::atomic<bool> mt_freeze_stop{false};
static std::atomic<bool> mt_freeze_running{false};
// what the primary thread tells the watchdog (written once per on_idle, read from the watchdog's thread): when it last came round, and
// whether a level is being loaded (loading steps are allowed to take longer)
static std::atomic<u64> mt_freeze_tick{0};
static std::atomic<bool> mt_freeze_loading{false};

CTimer FreezeTimer;
// coop: the freeze watcher's two lines (coop_device_stalls.h): a stretch without a pass of the main loop, told once at the stock
// limit by mt_FreezeThread, and its end, told by the pass that ends it (on_idle).
static coop::device::FrameWatch g_coop_frames;

// coop: a line coop_device_stalls.h made, if it made one
static void coop_tell(const coop::device::Text& line)
{
	if (line)
		Msg("%s", line.text);
}

void mt_FreezeThread(void *ptr) {
	float freezetime = 0.f;
	float repeatcheck = 500.f;

	while (!mt_freeze_stop.load())
	{
		PROF_EVENT();

		if (mt_freeze_loading.load(std::memory_order_relaxed))
			freezetime = 25000.0f;
		else
			freezetime = 5000.0f;

		repeatcheck = 500.f;

		START_PROFILE("Check timer");
		const u64 last_tick = mt_freeze_tick.load(std::memory_order_relaxed);
		coop_tell(g_coop_frames.stalled(coop::device::steady_ms(), u32(freezetime))); // coop: once per stretch, before the flush writes it out
		if (float(double(CPU::QPC() - last_tick) / double(CPU::qpc_freq)) * 1000.f > freezetime)
		{
			FlushLog();
			repeatcheck = 5000.f;
		}
		STOP_PROFILE;

		// in slices, so that RunEnd() does not wait for the whole interval
		for (float waited = 0.f; waited < repeatcheck && !mt_freeze_stop.load(); waited += 20.f)
			Sleep(20);
	}
	mt_freeze_running.store(false);
}

void CRenderDevice::on_idle()
{
	mt_freeze_tick.store(CPU::QPC(), std::memory_order_relaxed);
	mt_freeze_loading.store(!g_loading_events.empty(), std::memory_order_relaxed);
	FreezeTimer.Start();
	coop_tell(g_coop_frames.began(coop::device::steady_ms())); // coop: the end of a stretch the freeze watcher told of, with its length

	if (!b_is_Ready)
	{
		Sleep(100);
		return;
	}

	PROF_FRAME("X-RAY Primary thread");
	PROF_EVENT();

	// Anomaly Coop: not TimerGlobal, a paused game has frames too
	const u32 CoopFrameStartTime = timeGetTime();

	START_PROFILE("Set stat gathering");
	if (psDeviceFlags.test(rsStatistic))
		g_bEnableStatGather = TRUE;
	else g_bEnableStatGather = FALSE;
	STOP_PROFILE;

	if (g_loading_events.size())
	{
		PROF_EVENT("Pop loading event");
		if (g_loading_events.front()())
			g_loading_events.pop_front();
		pApp->LoadDraw();
		return;
	}

	if (!Device.dwPrecacheFrame && !g_SASH.IsBenchmarkRunning() && g_bLoaded)
	{
		PROF_EVENT("Start xrSASH Benchmark");
		g_SASH.StartBenchmark();
	}

	if (Device.ModelDefferClear)
	{
		Device.ModelDefferClear();
	}

	{
		PROF_EVENT("seqParallelBeforRender");
		xrCriticalSectionGuard guard(&Device.seqParallelBeforRenderCS);

		// A callback invoked here can destroy an object that owns a particle
		// group, and PS::CParticleGroup::SItem::~SItem cancels its own pending
		// entry in this very vector. That cancellation clears the entry in
		// place instead of erasing it, so the vector never changes size while
		// we walk it. Skip the cleared entries; the clear() below drops them.
		// Index by position and copy each delegate before invoking it, so an
		// entry appended by a callback is still handled safely.
		for (size_t it = 0; it < Device.seqParallelBeforRender.size(); ++it)
		{
			auto Callback = Device.seqParallelBeforRender[it];
			if (Callback)
				Callback();
		}

		Device.seqParallelBeforRender.clear();
	}

	FrameMove();

	// Precache
	if (dwPrecacheFrame)
	{
		PROF_EVENT("Precache frame");
		float factor = float(dwPrecacheFrame) / float(dwPrecacheTotal);
		float angle = PI_MUL_2 * factor;
		vCameraDirection.set(_sin(angle), 0, _cos(angle));
		vCameraDirection.normalize();
		vCameraTop.set(0, 1, 0);
		vCameraRight.crossproduct(vCameraTop, vCameraDirection);

		mView.build_camera_dir(vCameraPosition, vCameraDirection, vCameraTop);
	}

	// Matrices
	START_PROFILE("Matrices");
	mFullTransform.mul(mProject, mView);
	mFullTransformHud.mul(mProjectHud, mView);
	m_pRender->SetCacheXform(mView, mProject);

	// Previous frame data -- 
	mView_prev = mView_saved;
	mProject_prev = mProject_saved;
	//mFullTransform_prev = mFullTransform_saved; // Unused?

	m_pRender->SetCacheXform_prev(mView_prev, mProject_prev);

	// Save previous frame grass benders data
	IGame_Persistent::grass_data& GData = g_pGamePersistent->grass_shader_data;

	GData.prev_pos[0].set(Device.vCameraPosition.x, Device.vCameraPosition.y, Device.vCameraPosition.z, -1);
	GData.prev_dir[0].set(0.0f, -99.0f, 0.0f, 1.0f);

	for (int pBend = 1; pBend < _min(16, ps_ssfx_grass_interactive.y + 1); pBend++)
	{
		GData.prev_pos[pBend].set(GData.pos[pBend].x, GData.pos[pBend].y, GData.pos[pBend].z, GData.radius_curr[pBend]);
		GData.prev_dir[pBend].set(GData.dir[pBend].x, GData.dir[pBend].y, GData.dir[pBend].z, GData.str[pBend]);
	}

	// Save wind animation position
	wind_anim_prev = wind_anim_saved;
	wind_anim_saved = g_pGamePersistent->Environment().wind_anim;

	//RCache.set_xform_view ( mView );
	//RCache.set_xform_project ( mProject );
	D3DXMatrixInverse((D3DXMATRIX*)&mInvFullTransform, 0, (D3DXMATRIX*)&mFullTransform);

	vCameraPosition_saved = vCameraPosition;
	mFullTransform_saved = mFullTransform;
	mView_saved = mView;
	mProject_saved = mProject;
	STOP_PROFILE;

	Device.isRendering = true;
	Device.LuaGCCount = 0;
	Device.LuaGCDone = false;

	// *** Resume threads
	// Capture end point - thread must run only ONE cycle
	// Release start point - allow thread to run
	START_PROFILE("Resume threads");
	mt_csLeave.Enter();
	mt_csEnter.Leave();
	STOP_PROFILE;

// iOS: the CADisplayLink the app runs on and the Metal drawables already pace the menu to the display. This busy-wait counts
// from the end of the previous wait, so a frame that finishes just after its vsync costs the next one too (30 fps in the menu on a
// 60 Hz iPad) and the spin keeps a core at 100%.
#if defined(ECO_RENDER) && !defined(XR_PLATFORM_IOS) // ECO_RENDER START
	// Anomaly Coop (b73): this one spins, a map server sleeps below
	if (!g_dedicated_server && (Device.Paused() || IsMainMenuActive() || ps_framelimiter))
	{
		PROF_EVENT("Eco Render");

		if (refresh_rate == 0)
			refresh_rate = GetMonitorRefresh();

		float rr;

		if (ps_framelimiter)
			rr = 1.f / ps_framelimiter;
		else
			rr = refresh_rate;

		time_span = std::chrono::duration_cast<std::chrono::duration<float>>(tcurrentf - tlastf);
		while (time_span.count() < rr)
		{
			tcurrentf = std::chrono::high_resolution_clock::now();
			time_span = std::chrono::duration_cast<std::chrono::duration<float>>(tcurrentf - tlastf);
		}
		tlastf = std::chrono::high_resolution_clock::now();
	}
#endif // ECO_RENDER END

#ifndef DEDICATED_SERVER
	Statistic->RenderTOTAL_Real.FrameStart();
	Statistic->RenderTOTAL_Real.Begin();

	if (b_is_Active && Begin())
	{
		START_PROFILE("Process seqRender");
		seqRender.Process(rp_Render);
		STOP_PROFILE;

		if (psDeviceFlags.test(rsCameraPos) || psDeviceFlags.test(rsStatistic) || Statistic->errors.size())
		{
			PROF_EVENT("Draw statistics");
			Statistic->Show();
		}

		End();
	}
	Statistic->RenderTOTAL_Real.End();
	Statistic->RenderTOTAL_Real.FrameEnd();
	Statistic->RenderTOTAL.accum = Statistic->RenderTOTAL_Real.accum;
#endif // #ifndef DEDICATED_SERVER
	Device.isRendering = false;

	// *** Suspend threads
	// Capture startup point
	// Release end point - allow thread to wait for startup point
	START_PROFILE("Suspend threads");
	mt_csEnter.Enter();
	mt_csLeave.Leave();
	STOP_PROFILE;

	// Ensure, that second thread gets chance to execute anyway
	if (dwFrame != mt_Thread_marker)
	{
		PROF_EVENT("Execute second thread");
		for (u32 pit = 0; pit < Device.seqParallel.size(); pit++)
			Device.seqParallel[pit]();
		Device.seqParallel.clear_not_free();
		seqFrameMT.Process(rp_Frame);
	}

#ifdef XR_ENGINE_HAS_SCRIPT_SOUND_DEFERRED
	script_sound_deferred::drain(); // coop: the sound processor has finished this frame (apple: after the mt_Thread join)
#endif

	if (psLua_ParallelGC_debug && psLua_ParallelGC && Device.LuaGCDebug)
	{
		Device.LuaGCDebug();
	}

	// Anomaly Coop: the work of the frame without the sleep, for coop_mapserver_stats. A map server keeps to 30 frames a second.
	// (apple, M3-C: replaces the old DEDICATED_SERVER-only TimerGlobal timing; timeGetTime keeps counting in a paused game.)
	const u32 CoopFrameTime = timeGetTime() - CoopFrameStartTime;
	frame_work.add(CoopFrameTime);
	if (g_dedicated_server)
	{
		const u32 DSUpdateDelta = 1000 / g_svDedicateServerUpdateReate;
		if (CoopFrameTime < DSUpdateDelta)
			Sleep(DSUpdateDelta - CoopFrameTime);
	}
	if (!b_is_Active)
		Sleep(1);
}

#ifdef INGAME_EDITOR
void CRenderDevice::message_loop_editor()
{
    m_editor->run();
    m_editor_finalize(m_editor);
    xr_delete(m_engine);
}
#endif // #ifdef INGAME_EDITOR

void CRenderDevice::Screenshot()
{
	PROF_EVENT();
	Render->Screenshot();
}

void CRenderDevice::message_loop()
{
#ifdef INGAME_EDITOR
    if (editor())
    {
        message_loop_editor();
        return;
    }
#endif
#ifdef XR_PLATFORM_APPLE
	// Blocking form for tools; the app normally calls RunFrame() from SDL_AppIterate instead.
	while (!xr_window::QuitRequested())
		RunFrame();
#else
	MSG msg;
	PeekMessage(&msg, NULL, 0U, 0U, PM_NOREMOVE);
	while (msg.message != WM_QUIT)
	{
		if (PeekMessage(&msg, NULL, 0U, 0U, PM_REMOVE))
		{
			TranslateMessage(&msg);
			DispatchMessage(&msg);
			continue;
		}
		on_idle();
	}
#endif
}

#ifdef XR_PLATFORM_APPLE
void CRenderDevice::RunFrame()
{
	xr_window::PumpEvents();
	if (m_bResizePending)
	{
		m_bResizePending = false;
		if (b_is_Ready)
			Reset();
	}
	on_idle();
}
#endif

#ifdef XR_USE_DISCORD
void mt_DiscordThread(void*)
{
	while (true)
	{
		if (!pApp)
		{
			Msg("[Discord] pApp destroyed, killing thread");
			return;
		}

		//Discord
		if (use_discord && psDeviceFlags2.test(rsDiscord))
		{
			START_PROFILE("Discord");
			discord_core->RunCallbacks();
			updateDiscordPresence();
			STOP_PROFILE;
			Sleep(int(discord_update_rate * 1000));
		}
		else
		{
			Sleep(1000); // Sleep for 1 second if Discord is not used or disabled
		}
	}
}
#endif // XR_USE_DISCORD

void CRenderDevice::Run()
{
	RunBegin();
	message_loop();
	RunEnd();
}

void CRenderDevice::RunBegin()
{
	// DUMP_PHASE;
	g_bLoaded = FALSE;
	Log("Starting engine...");
	thread_name("X-RAY Primary thread");
	// Startup timers and calculate timer delta
	dwTimeGlobal = 0;
	Timer_MM_Delta = 0;
	{
		u32 time_mm = timeGetTime();
		while (timeGetTime() == time_mm); // wait for next tick
		u32 time_system = timeGetTime();
		u32 time_local = TimerAsync();
		Timer_MM_Delta = time_system - time_local;
	}
	// Start all threads
	// InitializeCriticalSection (&mt_csEnter);
	// InitializeCriticalSection (&mt_csLeave);
	mt_csEnter.Enter();
	mt_bMustExit.store(FALSE, std::memory_order_release);
	mt_freeze_stop.store(false);
	mt_freeze_running.store(true);
	thread_spawn(mt_FreezeThread, "Freeze detecting thread", 0, 0);
	thread_spawn(mt_Thread, "X-RAY Secondary thread", 0, this);
#ifdef XR_USE_DISCORD
	thread_spawn(mt_DiscordThread, "X-RAY Discord thread", 0, 0);
#endif
	// Message cycle
	seqAppStart.Process(rp_AppStart);
	m_pRender->ClearTarget();
	if (g_dedicated_server)
		b_is_Active = TRUE; // Anomaly Coop: the hidden window is never activated, and the clocks of an inactive game stand still
	else
		SetForegroundWindow(m_hWnd);
}

void CRenderDevice::RunEnd()
{
	seqAppEnd.Process(rp_AppEnd);
	// Stop Balance-Thread
	mt_bMustExit.store(TRUE, std::memory_order_release);
	mt_csEnter.Leave();
	while (mt_bMustExit.load(std::memory_order_acquire)) Sleep(0);
	// Stop the freeze watchdog too (it flushes the log from its own thread) and wait until it is gone, like a join: it uses the log and
	// the file system, which the teardown after this destroys. It looks at the stop flag every 20 ms and a flush takes milliseconds.
	mt_freeze_stop.store(true);
	for (int waited_ms = 0; mt_freeze_running.load(); waited_ms += 5)
	{
		Sleep(5);
		if (waited_ms == 5000)
			fprintf(stderr, "xrEngine: still waiting for the freeze watchdog to stop\n"); // (not Msg: it may be the log that is stuck)
	}
	// DeleteCriticalSection (&mt_csEnter);
	// DeleteCriticalSection (&mt_csLeave);

	secondary_tasks.wait(); // Anomaly Coop (M3-C, R3): b73 joins its frame-task group here; the apple port keeps the group empty (staged)
#ifdef XR_ENGINE_HAS_SCRIPT_SOUND_DEFERRED
	script_sound_deferred::drain(); // coop: release remaining sounds before the sound core shuts down
#endif
	ParticleWorkerCallback.clear();
}

u32 app_inactive_time = 0;
u32 app_inactive_time_start = 0;

void CRenderDevice::FrameMove()
{
	PROF_EVENT();

#ifdef XR_PLATFORM_APPLE
	if (__atomic_exchange_n(&g_monitor_list_dirty, 0, __ATOMIC_SEQ_CST))
#else
	if (InterlockedExchange(&g_monitor_list_dirty, 0))
#endif
		refresh_vid_monitor_list();

	dwFrame++;
	Core.dwFrame = dwFrame;
	renderdoc_poll_captures(); // Anomaly Coop (M3-C, R3): render-doc hotkey polling (M3-B staged, implementation in apple tree)
	dwTimeContinual = coop::continual_ms(TimerMM.GetElapsed_ms(), app_inactive_time, app_inactive_time_start, !!b_is_Active); // Anomaly Coop: it never goes back
	if (psDeviceFlags.test(rsConstantFPS))
	{
		PROF_EVENT("Constant FPS");

		// 20ms = 50fps
		//fTimeDelta = 0.020f;
		//fTimeGlobal += 0.020f;
		//dwTimeDelta = 20;
		//dwTimeGlobal += 20;
		// 33ms = 30fps
		fTimeDelta = 0.033f;
		fTimeGlobal += 0.033f;
		dwTimeDelta = 33;
		dwTimeGlobal += 33;
	}
	else
	{
		PROF_EVENT("Timer FPS");

		// Timer
		float fPreviousFrameTime = Timer.GetElapsed_sec();
		Timer.Start(); // previous frame
		fTimeDelta = 0.1f * fTimeDelta + 0.9f * fPreviousFrameTime;
		// smooth random system activity - worst case ~7% error
		//fTimeDelta = 0.7f * fTimeDelta + 0.3f*fPreviousFrameTime; // smooth random system activity
		if (fTimeDelta > .1f)
			fTimeDelta = .1f; // limit to 15fps minimum
		if (fTimeDelta <= 0.f)
			fTimeDelta = EPS_S + EPS_S; // limit to 15fps minimum
		if (Paused())
			fTimeDelta = 0.0f;
		// u64 qTime = TimerGlobal.GetElapsed_clk();
		fTimeGlobal = TimerGlobal.GetElapsed_sec(); //float(qTime)*CPU::cycles2seconds;
		u32 _old_global = dwTimeGlobal;
		dwTimeGlobal = TimerGlobal.GetElapsed_ms();
		dwTimeDelta = dwTimeGlobal - _old_global;
	}
	// Frame move
	Statistic->EngineTOTAL.Begin();

	ShaderBus::frame_latch();

	// TODO: HACK to test loading screen.
	//if(!g_bLoaded)
	START_PROFILE("Process seqFrame");
	Device.seqFrame.Process(rp_Frame);
	STOP_PROFILE;

	// Anomaly Coop: free cursor in windowed menus: a menu may have opened or closed this frame
	UpdateCursorClip();

	g_bLoaded = TRUE;
	//else
	// seqFrame.Process(rp_Frame);
	Statistic->EngineTOTAL.End();
}

ENGINE_API BOOL bShowPauseString = TRUE;
#include "IGame_Persistent.h"

void CRenderDevice::Pause(BOOL bOn, BOOL bTimer, BOOL bSound, LPCSTR reason)
{
	PROF_EVENT();

	static int snd_emitters_ = -1;

	if (g_bBenchmark || g_dedicated_server) // Anomaly Coop: a map server serves players, it never stops the clock
		return;
#ifndef DEDICATED_SERVER
	if (bOn)
	{
		if (!Paused())
			bShowPauseString =
#ifdef INGAME_EDITOR
                editor() ? FALSE :
#endif // #ifdef INGAME_EDITOR
#ifdef DEBUG
                !xr_strcmp(reason, "li_pause_key_no_clip") ? FALSE :
#endif // DEBUG
				TRUE;

		if (bTimer && (!g_pGamePersistent || g_pGamePersistent->CanBePaused()))
		{
			g_pauseMngr().Pause(true);
#ifdef DEBUG
            if (!xr_strcmp(reason, "li_pause_key_no_clip"))
                TimerGlobal.Pause(FALSE);
#endif // DEBUG
		}

		if (bSound && ::Sound)
		{
			snd_emitters_ = ::Sound->pause_emitters(true);
#ifdef DEBUG
			// Log("snd_emitters_[true]",snd_emitters_);
#endif // DEBUG
		}
	}
	else
	{
		if (bTimer && g_pauseMngr().Paused())
		{
			fTimeDelta = EPS_S + EPS_S;
			g_pauseMngr().Pause(false);
		}

		if (bSound)
		{
			if (snd_emitters_ > 0) //avoid crash
			{
				snd_emitters_ = ::Sound->pause_emitters(false);
#ifdef DEBUG
				// Log("snd_emitters_[false]",snd_emitters_);
#endif
			}
			else
			{
#ifdef DEBUG
                Log("Sound->pause_emitters underflow");
#endif
			}
		}
	}

#endif
}

bool CRenderDevice::Paused()
{
	return g_pauseMngr().Paused();
}

extern int g_free_cursor; // coop: console g_free_cursor 0/1 (xr_ioc_cmd.cpp)
// apple (M3-C, R3): Win32 EqualRect is not in the xr_window subset; the same bit-for-bit compare
#ifdef XR_PLATFORM_APPLE
static inline BOOL coop_rect_equal(const RECT* a, const RECT* b)
{
	return a->left == b->left && a->top == b->top && a->right == b->right && a->bottom == b->bottom;
}
#define coop_EqualRect coop_rect_equal
#else
#define coop_EqualRect EqualRect
#endif
// Anomaly Coop: free cursor in windowed menus
// The one place that calls ClipCursor while the game runs: the render layers, the screenmode console command, device
// create / reset and the main menu all come here. cursor_should_clip() decides; ClipCursor runs only when the answer
// or the client rectangle changes. `force` re-applies it regardless (after a reset, a resize or an activation the
// rectangle may have moved). Main thread only. ShowCursor is not touched here.
void CRenderDevice::UpdateCursorClip(bool force)
{
	if (!m_hWnd || g_dedicated_server) // Anomaly Coop: ClipCursor is the desktop's, it would catch the player's cursor
		return;

	const bool want_clip = cursor_should_clip(m_window_focused, g_screenmode, m_ui_cursor_visible.load(),
		static_cast<u32>(g_free_cursor));

	RECT rect = {};
	if (want_clip)
	{
		GetClientRect(m_hWnd, &rect);
		MapWindowPoints(m_hWnd, nullptr, reinterpret_cast<LPPOINT>(&rect), 2);
	}

	if (!force && want_clip == m_cursor_clipped && (!want_clip || coop_EqualRect(&rect, &m_cursor_clip_rect)))
		return;

	if (!ClipCursor(want_clip ? &rect : nullptr))
		return; // refused (another desktop is active, say): keep the cache as it was, the next call tries again

	m_cursor_clipped = want_clip;
	m_cursor_clip_rect = rect;
}

// coop: a window switch blocks the main thread inside its window message: in exclusive fullscreen the render's handler
// (CHW::OnAppActivate / OnAppDeactivate, maybe the first of its sequence) makes the swap chain leave or take the display, for
// many seconds on some systems. The game layer holds its session link from before the sequence on
// (IGame_Persistent::OnWindowSwitchBegin), and its next frame decides again, as after a device reset. A switch of
// coop::device::kLongMs or more gets a line on the steady clock.
static u64 coop_window_switch_begins()
{
	if (g_pGamePersistent)
		g_pGamePersistent->OnWindowSwitchBegin();
	return coop::device::steady_ms();
}

static void coop_window_switch_ended(LPCSTR head, u64 from_ms)
{
	coop_tell(coop::device::took(head, from_ms, coop::device::steady_ms()));
}

#ifndef XR_PLATFORM_APPLE
void CRenderDevice::OnWM_Activate(WPARAM wParam, LPARAM lParam)
{
	if (g_dedicated_server)
		return; // Anomaly Coop: active from Run() on, whatever the desktop does

	u16 fActive = LOWORD(wParam);
	BOOL fMinimized = (BOOL)HIWORD(wParam);
	BOOL bActive = ((fActive != WA_INACTIVE) && (!fMinimized)) ? TRUE : FALSE;
	OnAppActive(bActive != FALSE);
}
#endif

void CRenderDevice::OnAppActive(bool bActive)
{
	if (g_dedicated_server)
		return; // Anomaly Coop: active from Run() on, whatever the desktop does (apple: the SDL path runs through here too)

	m_window_focused = (bActive != FALSE); // Anomaly Coop: free cursor in windowed menus

	if (psDeviceFlags2.test(rsAlwaysActive) && g_screenmode != 2)
	{
		Device.b_is_Active = TRUE;

		if (Device.b_hide_cursor != bActive)
		{
			Device.b_hide_cursor = bActive;

			if (Device.b_hide_cursor)
			{
				ShowCursor(FALSE);
				UpdateCursorClip(true); // Anomaly Coop: free cursor in windowed menus
				pInput->OnAppActivate();
			}
			else
			{
				ShowCursor(TRUE);
				UpdateCursorClip(true); // Anomaly Coop: free cursor in windowed menus
				pInput->OnAppDeactivate();
			}
		}

		return;
	}

	if (bActive != Device.b_is_Active)
	{
		Device.b_is_Active = bActive;

		if (Device.b_is_Active)
		{
			const u64 coop_switch_from = coop_window_switch_begins(); // coop: the session link is held through the switch
			Device.seqAppActivate.Process(rp_AppActivate);
			coop_window_switch_ended("* device: activating the window took", coop_switch_from); // coop: a long switch gets a line
			app_inactive_time += TimerMM.GetElapsed_ms() - app_inactive_time_start;

#ifndef DEDICATED_SERVER
# ifdef INGAME_EDITOR
            if (!editor())
# endif // #ifdef INGAME_EDITOR
			ShowCursor(FALSE);
			UpdateCursorClip(true); // Anomaly Coop: free cursor in windowed menus
#endif // #ifndef DEDICATED_SERVER
		}
		else
		{
			app_inactive_time_start = TimerMM.GetElapsed_ms();
			const u64 coop_switch_from = coop_window_switch_begins(); // coop: the session link is held through the switch
			Device.seqAppDeactivate.Process(rp_AppDeactivate);
			coop_window_switch_ended("* device: deactivating the window took", coop_switch_from); // coop: a long switch gets a line
			ShowCursor(TRUE);
			UpdateCursorClip(true); // Anomaly Coop: free cursor in windowed menus
		}
	}
}

void CRenderDevice::AddSeqFrame(pureFrame* f, bool mt)
{
	PROF_EVENT();

	if (mt)
		seqFrameMT.Add(f, REG_PRIORITY_HIGH);
	else
		seqFrame.Add(f, REG_PRIORITY_LOW);
}

void CRenderDevice::RemoveSeqFrame(pureFrame* f)
{
	PROF_EVENT();

	seqFrameMT.Remove(f);
	seqFrame.Remove(f);
}

CLoadScreenRenderer::CLoadScreenRenderer()
	: b_registered(false)
{
}

void CLoadScreenRenderer::start(bool b_user_input)
{
	PROF_EVENT();

	Device.seqRender.Add(this, 0);
	b_registered = true;
	b_need_user_input = b_user_input;
}

void CLoadScreenRenderer::stop()
{
	PROF_EVENT();

	if (!b_registered)
		return;
	Device.seqRender.Remove(this);
	pApp->destroy_loading_shaders();
	b_registered = false;
	b_need_user_input = false;
}

void CLoadScreenRenderer::OnRender()
{
	PROF_EVENT();

	pApp->load_draw_internal();
}

void CRenderDevice::CSecondVPParams::SetSVPActive(bool bState) //--#SM+#-- +SecondVP+
{
	isActive = bState;
	if (g_pGamePersistent != NULL)
		g_pGamePersistent->m_pGShaderConstants->m_blender_mode.z = (isActive ? 1.0f : 0.0f);
}

bool CRenderDevice::CSecondVPParams::IsSVPFrame() //--#SM+#-- +SecondVP+
{
	return IsSVPActive() && Device.dwFrame % frameDelay == 0;
}
