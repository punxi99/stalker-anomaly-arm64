# Coop binder: exception guarantee on macOS (vs b73 SEH)

Status: **documented reduction, deliberate deferral** (review FIX-B, 2026-12-19). Not a bug to "fix" — restoring
the b73 semantics architecturally is out of scope for this port stage.

## What b73 does (Windows, `engine-b73/src/xrGame/script_binder.cpp`)

Every Lua method call of a `CScriptBinder` object goes through `call_routed()`, which wraps the call in
`__try/__except` with an SEH filter (`dropped_call`, EXCEPTION_POINTERS variant):

- a **native fault** (access violation, null dereference, …) inside the call is caught, logged (exception code,
  faulting address, Lua stack, C++ stack) and turned into `Call::Dropped`;
- the caller then `clear()`s the binder — the stock engine's behavior for a failed binder call — so the game
  keeps running without that object's script logic;
- a stack overflow skips the logging (no stack space for it) and still returns `EXCEPTION_EXECUTE_HANDLER`.

## What the Apple port does

macOS clang has no SEH (`coop_guarded_call.h` documents the same reduction at its level), so `call_routed()`
uses an ordinary `try/catch (...)`. Consequences:

| Event inside a binder's Lua call | b73 (Windows) | apple (macOS) |
| --- | --- | --- |
| C++ exception | Dropped, binder cleared, game continues | Dropped, binder cleared, game continues |
| Lua error | fatal (pcall-wrapped binders survive) | fatal (pcall-wrapped binders survive) |
| **Native fault** | caught by the filter → Dropped, binder cleared, game continues | **not caught** → process crashes via the system crash handler |

The diagnostic path on a crash is the system crash handler's log, not the binder's own
`! [binder] an exception ...` line. The crash-line code, the 16-per-call-site cap and the stack printing are
otherwise identical to b73.

## Why it is not "fixed"

The full guarantee needs Mach exception handling (`mach_msg`/`exc_server`, or `SIGSEGV` handlers +
`sigsetjmp`/`siglongjmp`) around every routed call, on every thread binders run on. That is a significant,
risky mechanism for a crash-only improvement over the stock engine — deferred, not silently dropped. The
reduction is also marked at the call site: `script_binder.cpp`, comment above `dropped_call()`.
