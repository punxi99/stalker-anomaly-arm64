// Coop game layer (R2, GAME-01/02): the Win32 API surface this layer uses that Common/PlatformApple.inl (the engine's
// shim) does not provide. The same-name-shim style of that file is kept: on Windows nothing is declared here (the real
// <windows.h>/<psapi.h> API is there), elsewhere every call is a POSIX/Mach equivalent with the semantics the call
// sites rely on. Include it after stdafx.h in the files that need it (see the list in docs/m1-core-port.md M3-A).
//
// What deliberately stays out of Common/PlatformApple.inl: the coop layer is the only user of these (map server
// processes, save-file housekeeping, the stats report), so the engine's shim stays as small as the engine needs it.
#pragma once

#include "Common/Platform.h" // the markers and, on Apple, PlatformApple.inl (DWORD, HANDLE, FILETIME, ...)

#ifndef _WIN32

#include <fnmatch.h>
#include <fcntl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <unistd.h>

#include <cstdio>
#include <cerrno>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <system_error>
#include <vector>

#include <libproc.h> // proc_pid_rusage: the process's own memory, what psapi's GetProcessMemoryInfo reported
#include <sys/resource.h>
#include <sys/types.h>

// ---------------------------------------------------------------- constants the call sites name
#define MOVEFILE_REPLACE_EXISTING 0x00000001
#define MOVEFILE_WRITE_THROUGH 0x00000008
#define ERROR_FILE_EXISTS 80
#define ERROR_FILE_NOT_FOUND 2 // matches the Windows value; map_file_error() in coop_join.cpp checks it against errno's ENOENT
#define ERROR_PATH_NOT_FOUND 3 // ditto, for a missing directory component
#define GetFileExInfoStandard 0

// Power-throttling thread modes (coop_manager.cpp SetThreadPriority of the current thread). macOS has no
// equivalent toggle; the constants keep the call site compiling and the priority call a no-op level.
#define THREAD_MODE_BACKGROUND_BEGIN 0x00010000
#define THREAD_MODE_BACKGROUND_END 0x00020000

#ifndef INVALID_HANDLE_VALUE // Common/PlatformApple.inl defines it too; keep this header standalone-safe
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#endif

// ---------------------------------------------------------------- file housekeeping (autosave, join cache, saves list)
inline DWORD GetFileAttributesA(const char* path) { return GetFileAttributes(path); }
inline BOOL SetFileAttributesA(const char* path, DWORD attr) { return SetFileAttributes(path, attr); }
inline BOOL DeleteFileA(const char* path) { return unlink(xr_native_path(path)) == 0; }

// The flags keep the Windows contract: MOVEFILE_REPLACE_EXISTING replaces the target atomically (rename(2));
// without it the target must survive - on Apple renamex_np(RENAME_EXCL) is the atomic no-replace rename (EEXIST,
// nothing replaced), on other POSIX the name is claimed with link(2) first (atomic, fails with EEXIST), then the
// source is unlinked. The flush of MOVEFILE_WRITE_THROUGH is done by the callers that need it
// (coop_autosave.cpp flush_to_disk) on the file itself.
inline BOOL MoveFileExA(const char* from, const char* to, DWORD flags)
{
	const char* src = xr_native_path(from);
	const char* dst = xr_native_path(to);
	if (flags & MOVEFILE_REPLACE_EXISTING)
		return ::rename(src, dst) == 0;
#ifdef __APPLE__
	return ::renamex_np(src, dst, RENAME_EXCL) == 0; // EEXIST when the target is there: nothing was replaced
#else
	if (::link(src, dst) != 0)
		return FALSE; // EEXIST when the target is there: nothing was replaced
	::unlink(src);
	return TRUE;
#endif
}

inline BOOL CopyFileA(const char* from, const char* to, BOOL fail_if_exists)
{
	namespace fs = std::filesystem;
	std::error_code ec;
	if (fail_if_exists)
	{
		// The no-overwrite contract holds against a concurrent writer too: the target's name is claimed first
		// (O_EXCL, atomic - EEXIST when it is there, nothing was replaced), the content is copied into the claim.
		// A copy that fails midway leaves the partial target, like the Windows call can; no existing file is
		// ever replaced. (GetLastError reads errno afterwards.)
		const char* dst_path = xr_native_path(to);
		const int fd = ::open(dst_path, O_WRONLY | O_CREAT | O_EXCL, 0644);
		if (fd < 0)
			return FALSE;
		FILE* out = ::fdopen(fd, "wb");
		if (!out)
		{
			::close(fd);
			return FALSE;
		}
		FILE* in = xr_fopen(from, "rb");
		if (!in)
		{
			std::fclose(out);
			return FALSE;
		}
		char buffer[64 * 1024];
		size_t got;
		while ((got = std::fread(buffer, 1, sizeof(buffer), in)) > 0)
			if (std::fwrite(buffer, 1, got, out) != got)
				break;
		const BOOL ok = (got == 0 && !std::ferror(in) && !std::ferror(out)) ? TRUE : FALSE;
		std::fclose(out);
		std::fclose(in);
		return ok;
	}
	if (!fs::copy_file(xr_native_path(from), xr_native_path(to), fs::copy_options::overwrite_existing, ec))
		return FALSE;
	return TRUE;
}

inline BOOL CreateDirectoryA(const char* path, void* /*security*/)
{
	return ::mkdir(xr_native_path(path), 0755) == 0; // FALSE with EEXIST, like the Windows call
}

// ---- FILETIME <-> SYSTEMTIME: the shim's FILETIMEs are built from st_mtime, so "local" is done by decomposing with
// localtime_r directly (FileTimeToLocalFileTime keeps the same 100 ns UTC ticks; only the pair of the two calls matters,
// as on Windows: (utc -> local) -> SYSTEMTIME is a local-time decomposition).
inline BOOL FileTimeToLocalFileTime(const FILETIME* utc, FILETIME* local)
{
	*local = *utc;
	return TRUE;
}

inline BOOL FileTimeToSystemTime(const FILETIME* ft, SYSTEMTIME* st)
{
	const unsigned long long hundred_ns = ((unsigned long long)(ft->dwHighDateTime) << 32) | ft->dwLowDateTime;
	const time_t secs = time_t(hundred_ns / 10000000ull - 11644473600ull); // FILETIME counts from 1601-01-01 UTC
	struct tm tmv;
	if (!localtime_r(&secs, &tmv))
		return FALSE;
	st->wYear = WORD(tmv.tm_year + 1900);
	st->wMonth = WORD(tmv.tm_mon + 1);
	st->wDayOfWeek = WORD(tmv.tm_wday);
	st->wDay = WORD(tmv.tm_mday);
	st->wHour = WORD(tmv.tm_hour);
	st->wMinute = WORD(tmv.tm_min);
	st->wSecond = WORD(tmv.tm_sec);
	st->wMilliseconds = WORD((hundred_ns / 10000ull) % 1000);
	return TRUE;
}

// UTC now as FILETIME (100 ns ticks from 1601-01-01), like the Windows call (coop_join_transition_load.cpp
// save freshness). The shim's other FILETIMEs are built from st_mtime, UTC seconds: the same clock here.
inline void GetSystemTimeAsFileTime(FILETIME* out)
{
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	const unsigned long long hundred_ns =
		(unsigned long long)(ts.tv_sec + 11644473600ll) * 10000000ull + (unsigned long long)ts.tv_nsec / 100ull;
	out->dwLowDateTime = DWORD(hundred_ns & 0xffffffffull);
	out->dwHighDateTime = DWORD(hundred_ns >> 32);
}

// ---- the saves-list / log-list walks (coop_dedicated.cpp list_saves, coop_mapserver.cpp log_names,
// coop_join_transition_load.cpp save freshness, keep_first_crash_log): the masks the layer uses are folder + "\\*.log"
// or folder + "\\*" + extension, so a folder split + fnmatch is enough.
struct WIN32_FIND_DATAA
{
	DWORD dwFileAttributes = 0;
	FILETIME ftCreationTime = {};
	FILETIME ftLastAccessTime = {};
	FILETIME ftLastWriteTime = {};
	DWORD nFileSizeHigh = 0;
	DWORD nFileSizeLow = 0;
	char cFileName[MAX_PATH] = {};
	char cAlternateFileName[16] = {};
};

struct WIN32_FILE_ATTRIBUTE_DATA
{
	DWORD dwFileAttributes = 0;
	FILETIME ftCreationTime = {};
	FILETIME ftLastAccessTime = {};
	FILETIME ftLastWriteTime = {};
	DWORD nFileSizeHigh = 0;
	DWORD nFileSizeLow = 0;
};

namespace coopwin32
{
// 100 ns units since 1601-01-01 UTC, the FILETIME b73 writes into its reports (SAVE_FILE list lines keep the value, so
// the encoding must match the Windows one, not be "any u64").
inline FILETIME filetime_of(const struct stat& st)
{
	const unsigned long long hundred_ns = (unsigned long long)(st.st_mtimespec.tv_sec) * 10000000ull +
	    11644473600ull * 10000000ull + (unsigned long long)(st.st_mtimespec.tv_nsec) / 100;
	FILETIME ft;
	ft.dwLowDateTime = DWORD(hundred_ns & 0xFFFFFFFFull);
	ft.dwHighDateTime = DWORD(hundred_ns >> 32);
	return ft;
}

inline DWORD attributes_of(const struct stat& st)
{
	DWORD attr = 0;
	if (S_ISDIR(st.st_mode))
		attr = FILE_ATTRIBUTE_DIRECTORY;
	return attr ? attr : FILE_ATTRIBUTE_NORMAL;
}

// A walk of a folder with a fnmatch pattern, collected at once (a saves folder or a log folder is small).
struct FindState
{
	std::vector<WIN32_FIND_DATAA> found;
	size_t index = 0;
};
} // namespace coopwin32

inline HANDLE FindFirstFileA(const char* mask, WIN32_FIND_DATAA* out)
{
	namespace fs = std::filesystem;
	// the mask comes in the engine's virtual form with '\\' separators: split on both separators, then walk the native dir
	std::string text(mask);
	const size_t cut = text.find_last_of("/\\");
	const std::string dir = cut == std::string::npos ? std::string(".") : text.substr(0, cut);
	const std::string pattern = cut == std::string::npos ? text : text.substr(cut + 1);
	coopwin32::FindState* state = new coopwin32::FindState();
	std::error_code ec;
	fs::directory_iterator it(fs::path(xr_native_path(dir.c_str())), ec), end;
	if (ec)
	{
		delete state;
		return INVALID_HANDLE_VALUE; // GetLastError reads errno afterwards, as the engine shim's does
	}
	for (; it != end; it.increment(ec))
	{
		if (ec)
			break;
		const std::string name = it->path().filename().string();
		if (fnmatch(pattern.c_str(), name.c_str(), 0) != 0)
			continue;
		struct stat st;
		if (::stat(it->path().c_str(), &st) != 0)
			continue;
		WIN32_FIND_DATAA data;
		data.dwFileAttributes = coopwin32::attributes_of(st);
		data.ftLastWriteTime = coopwin32::filetime_of(st);
		data.nFileSizeHigh = DWORD(uint64_t(st.st_size) >> 32);
		data.nFileSizeLow = DWORD(uint64_t(st.st_size) & 0xFFFFFFFFu);
		std::snprintf(data.cFileName, MAX_PATH, "%s", name.c_str());
		state->found.push_back(data);
	}
	if (state->found.empty())
	{
		delete state;
		return INVALID_HANDLE_VALUE;
	}
	*out = state->found.front();
	return HANDLE(state);
}

inline BOOL FindNextFileA(HANDLE handle, WIN32_FIND_DATAA* out)
{
	coopwin32::FindState* state = static_cast<coopwin32::FindState*>(handle);
	if (!state || state->index + 1 >= state->found.size())
		return FALSE;
	*out = state->found[++state->index];
	return TRUE;
}

inline BOOL FindClose(HANDLE handle)
{
	delete static_cast<coopwin32::FindState*>(handle);
	return TRUE;
}

inline BOOL GetFileAttributesExA(const char* path, DWORD /*level*/, WIN32_FILE_ATTRIBUTE_DATA* out)
{
	struct stat st;
	if (::stat(xr_native_path(path), &st) != 0)
		return FALSE;
	out->dwFileAttributes = coopwin32::attributes_of(st);
	out->ftLastWriteTime = coopwin32::filetime_of(st);
	out->nFileSizeHigh = DWORD(uint64_t(st.st_size) >> 32);
	out->nFileSizeLow = DWORD(uint64_t(st.st_size) & 0xFFFFFFFFu);
	return TRUE;
}

// ---------------------------------------------------------------- memory reports (map server's guard and stats line)
// MEMORYSTATUSEX and GlobalMemoryStatusEx come from Common/PlatformApple.inl (implemented over sysctl/host_statistics64
// in xrCore/Platform/PlatformApple.cpp); what is missing here is the process's own memory counters of psapi.
typedef struct _PROCESS_MEMORY_COUNTERS
{
	DWORD cb = 0;
	DWORD PageFaultCount = 0;
	SIZE_T PeakWorkingSetSize = 0;
	SIZE_T WorkingSetSize = 0;
	SIZE_T QuotaPeakPagedPoolUsage = 0;
	SIZE_T QuotaPagedPoolUsage = 0;
	SIZE_T QuotaPeakNonPagedPoolUsage = 0;
	SIZE_T QuotaNonPagedPoolUsage = 0;
	SIZE_T PagefileUsage = 0;
	SIZE_T PeakPagefileUsage = 0;
} PROCESS_MEMORY_COUNTERS;

typedef struct _PROCESS_MEMORY_COUNTERS_EX : _PROCESS_MEMORY_COUNTERS
{
	// Windows flattens the base counters into _EX (mem.cb is a direct member); the shim nests them
	// under `pc`, which broke `mem.cb = sizeof(mem)` in the coop stats. Inheriting keeps the same
	// layout (counters first, PrivateUsage last) and exposes cb/WorkingSetSize/... directly.
	SIZE_T PrivateUsage = 0;
} PROCESS_MEMORY_COUNTERS_EX;

inline BOOL GetProcessMemoryInfo(HANDLE, PROCESS_MEMORY_COUNTERS* out, DWORD cb)
{
	// the coop stats reads the _EX form (PrivateUsage) through a reinterpret_cast, so fill the _EX layout when the
	// caller's buffer is that big, else the base one
	PROCESS_MEMORY_COUNTERS_EX full;
	rusage_info_current usage;
	if (::proc_pid_rusage(::getpid(), RUSAGE_INFO_CURRENT, reinterpret_cast<rusage_info_t*>(&usage)) != 0)
		return FALSE;
	full.cb = sizeof(full);
	full.WorkingSetSize = SIZE_T(usage.ri_resident_size);
	full.PeakWorkingSetSize = SIZE_T(usage.ri_resident_size); // the peak is not kept here: the current value stands in
	full.PagefileUsage = SIZE_T(usage.ri_phys_footprint);
	full.PeakPagefileUsage = SIZE_T(usage.ri_phys_footprint);
	full.PrivateUsage = SIZE_T(usage.ri_phys_footprint); // what the process alone holds, the closest macOS reading
	if (cb >= sizeof(PROCESS_MEMORY_COUNTERS_EX))
		*reinterpret_cast<PROCESS_MEMORY_COUNTERS_EX*>(out) = full;
	else if (cb >= sizeof(PROCESS_MEMORY_COUNTERS))
		*out = full;
	return TRUE;
}

// The command line the process was started with (the engine shim has GetCommandLine, the coop layer names the A form)
inline const char* GetCommandLineA() { return GetCommandLine(); }

// `environ` is not exported on Darwin (coop_mapserver.cpp passes it to posix_spawnp): route through _NSGetEnviron().
#include <crt_externs.h>
#define environ (*_NSGetEnviron())

// ---------------------------------------------------------------- the log, as b73's core has it
// engine-b73's xrCore wraps the log in class xrLogger (src/xrCore/log.h, docs/m0-diff-map.md R6); the apple port still
// has the free functions, and log_name() is defined in xrCore/log.cpp without a header declaration. These two calls are
// all the game layer makes. TODO(R6): when xrLogger lands in apple/src/xrCore, this adapter goes.
namespace xrLogger
{
inline void FlushLog() { ::FlushLog(); }
LPCSTR log_name(); // defined in xrCore/log.cpp, declared in no header there (xrDebugNew.cpp declares it locally)
inline std::string GetLogPath()
{
	std::string path;
	if (FS.path_exist("$logs$"))
	{
		string_path root;
		FS.update_path(root, "$logs$", "");
		path = root;
	}
	path += log_name(); // the file the log writes ("Application_User.log")
	return path;
}
} // namespace xrLogger

#endif // !_WIN32
