# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project Overview

NSSM (Non-Sucking Service Manager) is a single-executable Windows NT service wrapper written in Win32 native C++. It starts any application as a Windows service, monitors it, and restarts it on failure. Supports GUI and CLI for install/remove/edit/control. Public Domain.

## Build

There are two toolchains, and they are not interchangeable:

| Purpose | Toolchain | Project / entry point | Output |
|---------|-----------|-----------------------|--------|
| **Release / distribution** | **VS2008 (v90), static CRT (`/MT`)** | `nssm90.sln` + `nssm.vcproj`; `build_vs2008.bat [Win32 / x64 / both]` or `build_vs2008_all.bat` | `out/Release/win32 or win64/nssm.exe` |
| Development / tests | VS2019+ (v142) | `nssm140.sln` + `nssm.vcxproj`; `build.bat [Release / Debug] [x64 / Win32]` | `out/<Config>/win32 or win64/nssm.exe` |

**Release binaries must be built with VS2008.** Its static CRT and
`_WIN32_WINNT 0x0500` target are what keep the single exe runnable on old
systems (XP/Win7) without a VC++ runtime. Do not publish a binary built from
`nssm.vcxproj` (VS2019+); that build exists only for fast iteration and for
the unit/integration tests. Tests may use C++11; production code must stay
C++03.

- `release.bat <tag>` is the only publishing path. It calls
  `build_vs2008.bat both`, refuses a dirty tree, and requires the tag to point
  at HEAD before invoking `gh release create`.
- Build-only VS2008 check (no admin, no service install):
  `build_vs2008.bat Win32` or `build_vs2008.bat x64`.
- Full VS2008 smoke test (requires Administrator; installs/removes a demo
  service): `verify_vs2008.bat`.
- Direct MSBuild against `nssm.vcxproj` is fine for development, never for
  release artifacts.

Four configurations: `Debug|Win32`, `Debug|x64`, `Release|Win32`, `Release|x64`. Output goes to `out/<Config>/win32 or win64/`. Intermediate files in `tmp/`.

**Pre-build step:** `version.cmd` runs `git describe --tags --long` and generates `version.h`. If not on a tagged commit, the version shows as prerelease.

**Message compiler:** `messages.mc` is compiled by `mc -u -U` into `messages.h`, `messages.rc`, and `MSG*.bin` files. Three languages: English, French, Italian.

**Linked libraries:** `psapi.lib`, `shlwapi.lib`. Unicode character set.

## C++ Standard

**C++03** — must remain compatible with **VS2008+**. No C++11/14/17 features. Target `_WIN32_WINNT 0x0500` (Windows 2000+).

## Architecture

Single entry point `_tmain()` in `nssm.cpp` dispatches to two modes:

### CLI mode (`nssm install|remove|edit|start|stop|restart|status|...`)
- Commands dispatched via string comparison in `_tmain()`
- Service operations delegate to `service.cpp` functions
- Settings get/set/dump handled by `settings.cpp` abstraction layer
- GUI launched via `nssm_gui()` in `gui.cpp`

### Service mode (SCM calls `service_main()`)
- `service.cpp` owns `nssm_service_t` struct (~123 fields) — all runtime state
- Config persisted in registry: `HKLM\SYSTEM\CurrentControlSet\Services\<name>\Parameters\`
- `registry.cpp` handles all registry I/O
- `io.cpp` creates background threads for stdout/stderr pipe → file with rotation
- `process.cpp` implements graceful shutdown: Ctrl-C → WM_CLOSE → WM_QUIT → TerminateProcess
- `hook.cpp` runs user-configured commands on lifecycle events (start/stop/exit/rotate/power)
- `monitor_service()` loop: start → wait → on exit decide action (restart/exit/suicide) → throttle if too fast

### Module responsibilities

| Module | Role |
|--------|------|
| `nssm.cpp/h` | Entry point, CLI dispatch |
| `nssm_util.cpp/h` | Pure utility functions (string ops, priority, affinity) shared with tests |
| `service.cpp/h` | Service lifecycle, install/remove/edit, monitoring, throttling |
| `gui.cpp/h` | Win32 tabbed property sheet (12 tabs) for service config |
| `process.cpp/h` | Process tree walking, graceful shutdown methods |
| `registry.cpp/h` | Registry persistence, parameter read/write |
| `settings.cpp/h` | Parameter name → get/set/dump function mapping |
| `io.cpp/h` | Pipe-based I/O redirection, log rotation thread |
| `hook.cpp/h` | Lifecycle event hooks with timeout enforcement |
| `account.cpp/h` | LSA policy, SID lookup, logon-as-service right |
| `event.cpp/h` | Event logging, error string formatting |
| `env.cpp/h` | Windows environment block manipulation |
| `console.cpp/h` | Console detection and allocation |
| `imports.cpp/h` | Dynamic API imports for backward compatibility |
| `utf8.cpp/h` | UTF-8/UTF-16 conversion, console codepage setup |

`nssm.h` is the master header that includes all others and defines shared constants (path lengths, throttle timers, stop methods, exit actions, priority classes).

## RAII Guards

| Guard | Header | Manages | Use for |
|-------|--------|---------|---------|
| `HandleGuard` | `guards.h` | `HANDLE` → `CloseHandle()` | Process/thread handles, file handles |
| `ScHandleGuard` | `guards.h` | `SC_HANDLE` → `CloseServiceHandle()` | SCM and service handles |
| `RegistryKeyGuard` | `guards.h` | `HKEY` → `RegCloseKey()` | Registry key handles |
| `ScopedHeapBuffer` | `heap_ptr.h` | `HeapAlloc`/`HeapFree` | Temporary heap allocations |

Prefer guards for local handles. Struct member handles (e.g. `service->process_handle`) are cleaned up in `cleanup_nssm_service()`.

## Testing

Run all tests: `run_all_tests.bat` (x64 unit + x86 unit + integration, 78 total).

Unit tests (60 cases) use catch2 in `tests/*.cpp`. They link against `nssm_util.cpp` instead of the full NSSM codebase. Test code may use C++11.

Integration tests (18 cases) use Pester 3.4 in `tests/integration/*.ps1`. They install/start/stop/remove real services and require Administrator privileges.

## VS2008 Compatibility

- No C++11 features in production code (no `auto`, range-for, lambdas, etc.)
- No static local variables (VS2008 has issues with POD initialization in static locals)
- Use `/MT` static CRT linking
- `tbuffer` (typedef for `std::vector<TCHAR>`) is used instead of raw heap allocations for variable-length data
