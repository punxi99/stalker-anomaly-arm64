#include "stdafx.h"
#ifndef XR_PLATFORM_APPLE
#include <malloc.h>
#endif
#include <errno.h>
#include "profiler.h"
#ifndef XR_PLATFORM_APPLE
#include "heap_walk.h" // Anomaly Coop: xr_heap::used_bytes (Win32; POSIX-ветка — заглушка)
#endif

#ifdef XR_PLATFORM_APPLE
// Mach / malloc-zone queries live in Platform/PlatformApple.cpp (their headers clash with xrCore's thread_t)
size_t xr_apple_heap_bytes_in_use();
void xr_apple_vm_info(size_t* free_bytes, size_t* reserved, size_t* committed);

// Anomaly Coop: one lock for the memory queries (log_vminfo, mem_usage): the walk/report runs once at a time
xrCriticalSection mem_lock;

XRCORE_API void vminfo(size_t* _free, size_t* reserved, size_t* committed)
{
	xr_apple_vm_info(_free, reserved, committed);
}

XRCORE_API void log_vminfo()
{
	xrCriticalSectionGuard g(mem_lock); // Anomaly Coop
	PROF_EVENT("log_vminfo");
	size_t w_free, w_reserved, w_committed;
	vminfo(&w_free, &w_reserved, &w_committed);
	Msg("* [apple]: free[%lld K], reserved[%lld K], committed[%lld K]", (long long)(w_free / 1024),
	    (long long)(w_reserved / 1024), (long long)(w_committed / 1024));
}

// Anomaly Coop (b73): on Windows this walks the CRT heap under mem_lock (heap_walk.h). The apple build keeps its
// Mach query (xr_apple_heap_bytes_in_use) — the malloc-zone walk there takes care of its own locking; the
// b73 signature mem_usage(bool assert) and the xr_heap::used_bytes call stay on the Windows branch (see
// docs/m3c-report-xrCore.md: xrMemory.h is outside this port's scope).
size_t xrMemory::mem_usage()
{
	xrCriticalSectionGuard g(mem_lock); // Anomaly Coop
	PROF_EVENT("mem_usage");
	return xr_apple_heap_bytes_in_use();
}
#else // XR_PLATFORM_APPLE

XRCORE_API void vminfo(size_t* _free, size_t* reserved, size_t* committed)
{
	MEMORY_BASIC_INFORMATION memory_info;
	memory_info.BaseAddress = 0;
	*_free = *reserved = *committed = 0;
	while (VirtualQuery(memory_info.BaseAddress, &memory_info, sizeof(memory_info)))
	{
		switch (memory_info.State)
		{
		case MEM_FREE:
			*_free += memory_info.RegionSize;
			break;
		case MEM_RESERVE:
			*reserved += memory_info.RegionSize;
			break;
		case MEM_COMMIT:
			*committed += memory_info.RegionSize;
			break;
		}
		memory_info.BaseAddress = (char*)memory_info.BaseAddress + memory_info.RegionSize;
	}
}

XRCORE_API void log_vminfo()
{
    xrCriticalSectionGuard g(mem_lock); // Anomaly Coop
	PROF_EVENT("log_vminfo");
	size_t w_free, w_reserved, w_committed;
	vminfo(&w_free, &w_reserved, &w_committed);
	Msg(
		"* [win32]: free[%lld K], reserved[%lld K], committed[%lld K]",
		w_free / 1024,
		w_reserved / 1024,
		w_committed / 1024
	);
}

xrCriticalSection mem_lock; // Anomaly Coop

size_t xrMemory::mem_usage(bool assert)
{
    xrCriticalSectionGuard g(mem_lock); // Anomaly Coop
	PROF_EVENT("mem_usage");
	// coop: the CRT heap is walked under its lock (heap_walk.h); _heapwalk walked it unlocked.
	const xr_heap::WalkResult walk = xr_heap::used_bytes(reinterpret_cast<HANDLE>(_get_heap_handle()));
	if (!walk.complete && assert)
		FATAL("bad heap walk");
	return walk.used;
}
#endif // XR_PLATFORM_APPLE
