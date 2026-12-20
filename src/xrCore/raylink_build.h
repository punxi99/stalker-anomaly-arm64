// RayLink Engine build number, read by raylink_version.h. 0 = a development build ("RayLink Engine dev").
// Keep 0 in the source tree. A release build gets its number in the build tree only: the anomaly-coop project runs
// `python tools/ci_sync.py --build N` before MSBuild (it rewrites this file in engine-ci), and tools/package.ps1 then
// checks that the exe says "RayLink Engine bN" for package version 0.N.0.
//
// apple (M3-B, R4): the macOS build has no ci_sync.py/package.ps1 pipeline, and the port targets RayLink b73
// (protocol 37) explicitly - so the build number is carried here, as the CI-injected release value would be.
#pragma once

#define RAYLINK_BUILD 73
