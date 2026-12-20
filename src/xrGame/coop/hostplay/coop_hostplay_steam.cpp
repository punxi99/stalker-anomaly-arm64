// Кооп: только там, где хост играет сам (docs/MODES.md)
// Anomaly Coop — Steam, the co-op's only (docs/MODES.md section 8): the invite polling of Manager::autostart, the two invite
// functions and their Lua exports. The co-op layer asks them (coop_hostplay_mode.cpp CoopLayer: join_request, register_lua); the
// Core's autostart keeps its retry queue and its rules for an address a layer was asked to join (the same one while in that game
// changes nothing).
#include "stdafx.h"
#include "pch_script.h"
#include "coop_hostplay_steam.h"
#include "xrCoop/coop_steam_join.h"
#include "coop/coop_lua.h" // lua_api::fill

#include <cstdio>
#ifdef _WIN32
#else
#include <dlfcn.h> // the Steam overlay lib is dlopen'ed on macOS (the Windows branch LoadLibrary's its dll)
#endif

namespace coop
{
namespace hostplay
{
namespace steam
{
namespace
{
constexpr u32 kSteamJoinPollMs = 500;
u64 g_next_poll = 0;

// The launcher's Steam mode: an invite accepted while the game runs leaves the tunnel's address in the file
// RAYLINK_STEAM_JOIN names. False: nothing there.
bool invite_waits(u16& port)
{
#ifdef _WIN32
	wchar_t path[1024];
	const DWORD length = GetEnvironmentVariableW(L"RAYLINK_STEAM_JOIN", path, 1024);
	if (length == 0 || length >= 1024)
		return false;
	FILE* file = _wfopen(path, L"rb");
	if (!file)
		return false;
	char text[32] = {};
	fread(text, 1, sizeof(text) - 1, file);
	fclose(file);
	_wremove(path);
#else
	// POSIX: the env var's value is already a narrow (UTF-8) path here; getenv's string is not written to
	const char* path = std::getenv("RAYLINK_STEAM_JOIN");
	if (!path || !*path)
		return false;
	FILE* file = fopen(path, "rb");
	if (!file)
		return false;
	char text[32] = {};
	fread(text, 1, sizeof(text) - 1, file);
	fclose(file);
	remove(path);
#endif
	u16 tunnel = 0;
	if (!steam_join::parse_tunnel(text, tunnel))
	{
		::Msg("! [coop] Steam invite: not an address");
		return false;
	}
	port = tunnel;
	return true;
}

// coop.steam_invite_ready() -> true when the launcher's Steam mode started this game with a lobby
int l_steam_invite_ready(lua_State* L)
{
	lua_pushboolean(L, invite_ready() ? 1 : 0);
	return 1;
}

// coop.steam_invite() -> bool: Steam's "invite a friend" window over the game
int l_steam_invite(lua_State* L)
{
	lua_pushboolean(L, invite_window() ? 1 : 0);
	return 1;
}
} // namespace

bool poll(u64 now, std::string& address)
{
	if (now < g_next_poll)
		return false;
	g_next_poll = now + kSteamJoinPollMs;
	u16 port = 0;
	if (!invite_waits(port))
		return false;
	string64 text;
	xr_sprintf(text, "%s:%u", steam_join::kLoopback, u32(port));
	address = text;
	return true;
}

bool invite_ready()
{
#ifdef _WIN32
	wchar_t lobby[32];
	const DWORD length = GetEnvironmentVariableW(L"RAYLINK_STEAM_LOBBY", lobby, 32);
	HMODULE api = GetModuleHandleW(L"steam_api64.dll");
	if (length == 0 || length >= 32 || !api)
		return false;
	typedef void*(__cdecl * friends_of_steam)();
	const friends_of_steam friends = reinterpret_cast<friends_of_steam>(GetProcAddress(api, "SteamAPI_SteamFriends_v018"));
	return friends && friends();
#else
	// macOS: the RayLink b73 launcher is Windows-only (docs/MODES.md section 8) and nothing here sets
	// RAYLINK_STEAM_LOBBY or provides steam_api64, so a macOS game honestly reports "no lobby"
	return false;
#endif
}

bool invite_window()
{
#ifdef _WIN32
	wchar_t lobby[32];
	const DWORD length = GetEnvironmentVariableW(L"RAYLINK_STEAM_LOBBY", lobby, 32);
	HMODULE api = GetModuleHandleW(L"steam_api64.dll");
	if (length == 0 || length >= 32 || !api)
		return false;
	typedef void*(__cdecl * friends_of_steam)();
	typedef void(__cdecl * invite_dialog)(void*, unsigned long long);
	const friends_of_steam friends = reinterpret_cast<friends_of_steam>(GetProcAddress(api, "SteamAPI_SteamFriends_v018"));
	const invite_dialog dialog = reinterpret_cast<invite_dialog>(GetProcAddress(api, "SteamAPI_ISteamFriends_ActivateGameOverlayInviteDialog"));
	if (!friends || !dialog)
		return false;
	void* steam_friends = friends(); // null when Steam refused this process (x_ray.cpp)
	if (!steam_friends)
		return false;
	dialog(steam_friends, _wcstoui64(lobby, nullptr, 10));
	return true;
#else
	// macOS: the same dlopen path as invite_ready, kept ready for a future Steam build (libsteam_api.dylib): the two
	// entry points and the lobby id are the only Windows-specific parts of the window call
	const char* lobby = std::getenv("RAYLINK_STEAM_LOBBY");
	if (!lobby || !*lobby)
		return false;
	void* api = dlopen("libsteam_api.dylib", RTLD_NOW);
	if (!api)
		return false;
	using friends_of_steam = void* (*)();
	using invite_dialog = void (*)(void*, unsigned long long);
	const friends_of_steam friends = reinterpret_cast<friends_of_steam>(dlsym(api, "SteamAPI_SteamFriends_v018"));
	const invite_dialog dialog = reinterpret_cast<invite_dialog>(dlsym(api, "SteamAPI_ISteamFriends_ActivateGameOverlayInviteDialog"));
	if (!friends || !dialog)
		return false;
	void* steam_friends = friends(); // null when Steam refused this process
	if (!steam_friends)
		return false;
	dialog(steam_friends, std::strtoull(lobby, nullptr, 10));
	return true;
#endif
}

void register_lua(lua_State* L)
{
	static const luaL_Reg fns[] = {
		{"steam_invite_ready", &l_steam_invite_ready},
		{"steam_invite", &l_steam_invite},
		{nullptr, nullptr},
	};
	lua_api::fill(L, nullptr, fns); // coop_script logs a missing coop
}
} // namespace steam
} // namespace hostplay
} // namespace coop
