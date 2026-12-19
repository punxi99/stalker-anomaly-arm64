// EngineThreading.cpp (the b73 mt-scheduler) is staged behind the R7/ISpatial refactor, but its
// two plain flags are already consumed by xr_object_list.cpp — define them here until the real
// module lands (b73 EngineThreading.cpp L19–20, same values).
#include "stdafx.h"

extern BOOL mt_Scheduler;   // EngineThreading.h (staged)
extern BOOL mt_SchedulerRT; // EngineThreading.h (staged)

BOOL mt_Scheduler = TRUE;
BOOL mt_SchedulerRT = FALSE;
