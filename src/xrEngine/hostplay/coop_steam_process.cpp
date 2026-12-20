// The Steam overlay of a co-op player's process. The launcher's Steam mode names its steam_api64.dll in RAYLINK_STEAM_API
// and puts SteamAppId and SteamGameId in the environment. Steam's overlay hooks the renderer only when Steam is up before the
// first D3D device, and that is all this process wants of Steam: the lobby and the tunnel live in the launcher's helper process.
//
// apple (M3-B, R5): ported from engine-b73 hostplay/coop_steam_process.cpp. LoadLibraryExW/GetProcAddress →
// dlopen/dlsym (the macOS Steam flat API lives in steam_api.dylib, same C entry points), the pump thread and its
// stop event → std::thread + std::atomic/std::chrono. The Win32 original is kept verbatim behind _WIN32.
#include "stdafx.h"
#include "../coop_process.h"

#ifdef _WIN32
#include <windows.h>

namespace
{
struct Overlay
{
	FARPROC run_callbacks = nullptr;
	HANDLE stop = NULL; // set by coop_steam_overlay_stop: the pump returns
	HANDLE pump = NULL;
};
Overlay overlay;

DWORD WINAPI coop_steam_pump(LPVOID)
{
	// the callbacks every 100 ms, as long as the engine lives
	do
		reinterpret_cast<void(__cdecl*)()>(overlay.run_callbacks)();
	while (WaitForSingleObject(overlay.stop, 100) == WAIT_TIMEOUT);
	return 0;
}
} // namespace

void coop_steam_overlay_start()
{
	wchar_t path[1024];
	const DWORD length = GetEnvironmentVariableW(L"RAYLINK_STEAM_API", path, 1024);
	if (length == 0 || length >= 1024)
		return;
	HMODULE api = LoadLibraryExW(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
	if (!api)
	{
		Msg("! [coop] Steam overlay: cannot load the library (%u)", GetLastError());
		return;
	}
	typedef int(__cdecl * init_flat)(char*);
	const init_flat init = reinterpret_cast<init_flat>(GetProcAddress(api, "SteamAPI_InitFlat"));
	const FARPROC run_callbacks = GetProcAddress(api, "SteamAPI_RunCallbacks");
	if (!init || !run_callbacks)
	{
		Msg("! [coop] Steam overlay: this library has no flat API");
		return;
	}
	char error[1024] = {};
	const int result = init(error);
	if (result != 0)
	{
		Msg("! [coop] Steam overlay: Steam refused (%d): %s", result, error);
		return;
	}
	Msg("[coop] Steam overlay: on");
	overlay.run_callbacks = run_callbacks;
	// no pump without a way to stop it: it must not outlive the device and the engine
	overlay.stop = CreateEventW(NULL, TRUE, FALSE, NULL);
	if (overlay.stop)
		overlay.pump = CreateThread(NULL, 0, coop_steam_pump, NULL, 0, NULL);
	if (overlay.pump)
		return;
	Msg("! [coop] Steam overlay: no callback pump (%u)", GetLastError());
	if (overlay.stop)
		CloseHandle(overlay.stop);
	overlay.stop = NULL;
}

void coop_steam_overlay_stop()
{
	if (!overlay.pump)
		return;
	SetEvent(overlay.stop);
	WaitForSingleObject(overlay.pump, INFINITE);
	CloseHandle(overlay.pump);
	CloseHandle(overlay.stop);
	overlay.pump = NULL;
	overlay.stop = NULL;
}
#else // apple / POSIX
#include <dlfcn.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <thread>

namespace
{
// SteamAPI_InitFlat answers 0 on success (the Windows code reads it as `int`); the flat API is stable C.
using init_flat = int (*)(char*);
using run_callbacks_fn = void (*)();

struct Overlay
{
	run_callbacks_fn run_callbacks = nullptr;
	std::atomic<bool> stop{false}; // set by coop_steam_overlay_stop: the pump returns
	std::thread pump;
	bool pumping = false;
};
Overlay overlay;

// The wait: sleep in small slices so stop is seen promptly (std::condition_variable without a paired
// notification per tick keeps this simpler and the latency is irrelevant for an overlay pump).
void coop_steam_pump_loop(Overlay* o)
{
	while (!o->stop.load(std::memory_order_acquire))
	{
		o->run_callbacks();
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
	}
}
} // namespace

void coop_steam_overlay_start()
{
	const char* path = std::getenv("RAYLINK_STEAM_API");
	if (!path || !*path)
		return;
	void* api = dlopen(path, RTLD_NOW | RTLD_LOCAL);
	if (!api)
	{
		Msg("! [coop] Steam overlay: cannot load the library (%s)", dlerror());
		return;
	}
	const init_flat init = reinterpret_cast<init_flat>(dlsym(api, "SteamAPI_InitFlat"));
	const run_callbacks_fn run_callbacks = reinterpret_cast<run_callbacks_fn>(dlsym(api, "SteamAPI_RunCallbacks"));
	if (!init || !run_callbacks)
	{
		Msg("! [coop] Steam overlay: this library has no flat API");
		return;
	}
	char error[1024] = {};
	const int result = init(error);
	if (result != 0)
	{
		Msg("! [coop] Steam overlay: Steam refused (%d): %s", result, error);
		return;
	}
	Msg("[coop] Steam overlay: on");
	overlay.run_callbacks = run_callbacks;
	overlay.stop.store(false, std::memory_order_release);
	try
	{
		overlay.pump = std::thread(coop_steam_pump_loop, &overlay);
	}
	catch (const std::system_error&)
	{
		Msg("! [coop] Steam overlay: no callback pump (thread refused)");
		return;
	}
	overlay.pumping = true; // no pump without a way to stop it: it must not outlive the device and the engine
}

void coop_steam_overlay_stop()
{
	if (!overlay.pumping)
		return;
	overlay.stop.store(true, std::memory_order_release);
	overlay.pump.join();
	overlay.pumping = false;
}
#endif // _WIN32
