#ifndef xrMemory_psoH
#define xrMemory_psoH
#pragma once

typedef void __stdcall pso_MemFill(void* dest, int value, u32 count);
typedef void __stdcall pso_MemFill32(void* dest, u32 value, u32 count);
typedef void __stdcall pso_MemCopy(void* dest, const void* src, u32 count);

// The portable fallback implementations. Declared here so xrMemory.h can give the Memory members
// constant initializers (see below): on clang the dynamic initialization order of globals differs
// from MSVC, and static initializers of other translation units (dx103DFluidManager's FluidManager
// is the first found) call Memory.mem_fill() BEFORE the xrMemory constructor has run — a null
// function pointer, SIGSEGV before main. With address-constant NSDMIs the Memory object is
// statically initialized, before every dynamic initializer in the binary.
extern pso_MemCopy xrMemCopy_x86;
extern pso_MemFill xrMemFill_x86;
extern pso_MemFill32 xrMemFill32_x86;
#endif
