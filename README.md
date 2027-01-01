# SynergyOverlay 0.2.0

SynergyOverlay is a read-only external NPC overlay for local Synergy gameplay. It reads the game process with `ReadProcessMemory` and draws through a transparent, non-activating Win32 window. It does not inject code, call functions inside the game process, write game memory, install hooks, or bypass anti-cheat protections.

## Build

Requirements: Windows 10/11, Visual Studio 2022 with the Desktop development with C++ workload, CMake 3.24 or newer.

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
```

The executable is written to `build/Release/SynergyOverlay.exe`. Keep `config.json` next to it.

## Use

1. Start Synergy.
2. Launch `SynergyOverlay.exe`.
3. The app detects Synergy automatically.
4. The overlay appears when a valid game camera and supported live NPCs are available.
5. Use F8 or Insert to show or hide the overlay.

The menu includes a **Max distance** trackbar from 0 to 20000 units. A value of 0 means unlimited range. Changes apply immediately and are saved to `config.json`.

## Update pipeline

- Full entity-list and class/team scan: every 500 ms.
- Cached NPC origin and collision bounds: every worker tick.
- View matrix: one nonblocking read per worker tick; there is no exact-equality retry loop or stale-matrix fallback.
- Worker tick target: 4 ms (250 Hz).
- Overlay window/UI refresh: 8 ms timer (125 Hz target).
- Runtime statistics report matrix ticks/sec, marker ticks/sec, matrix age and projection time.
- Screen-space smoothing is disabled.
- Matrix, origin and collision bounds are sampled in the same worker iteration before projection.

The external reader is not synchronized to the game's Present call. The matrix is sanity-checked for finite and plausible values, but not delayed while waiting for an identical second read.

## Projection

World-to-screen transformation and AABB projection use double-precision intermediate arithmetic. Each projection checks finite coordinates and positive `w > 0.01`. Edges crossing the camera near plane are clipped. NPCs beyond approximately 2600 units use a compact 2D fallback box around projected feet/head rather than unstable 3D edges. The Max distance filter uses projected forward depth and is applied only during drawing; cached NPCs are not removed by the distance setting.

The Source matrix is interpreted in the existing row-major layout: X from elements 0–3, Y from 4–7 and clip W from 12–15.

## NPC classification and netvars

The scanner uses client entity pointers, vtable/RTTI, ClientClass network names, RecvTable properties and replicated team numbers.

- Team 2 is hostile.
- Team 3 is friendly.
- Known hostile network class names include Scanner, CityScanner, Manhack, Strider, Metropolice, Combine, Antlion, Barnacle, Gunship and RollerMine.
- Generic `C_AI_BaseNPC` is not automatically hostile without a hostile class identifier, team 2 or a known hostile weapon.

Per-class RecvTable traversal looks for `m_iHealth`, `m_iMaxHealth`, `m_lifeState`, `m_iTeamNum`, `m_hActiveWeapon`, and armor properties. HP values are validated against the 1–100000 range; the guarded `0xAC` fallback is attempted only for Metrocop, Combine Soldier/Shotgunner and Vortigaunt when a class netvar does not yield a valid value. HP diagnostics show the selected offset, sample value and hasHealth result. ARM is shown only when an armor property is exposed by that NPC class; player-only armor offsets are not reused.

## Labels

NPC name and details are rendered on one line separated by `|`. Labels are hidden for very small boxes to reduce clutter. Vortigaunt uses its full class label.

## Focus and window behavior

The overlay is hidden and memory reading pauses when the game is minimized or another application is foreground. The SynergyOverlay menu is an allowed foreground window, so the distance slider can be adjusted while viewing the game. Reading resumes when the game or overlay menu becomes active.

The overlay uses `WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE`, `HTTRANSPARENT` for `WM_NCHITTEST` and `MA_NOACTIVATE` for `WM_MOUSEACTIVATE`. A Per-Monitor V2 DPI manifest is embedded in the executable.

Menu status reports `Overlay active`, `Paused: game minimized` or `Paused: other app active`.

## Scope

The process handle requests `PROCESS_VM_READ | PROCESS_QUERY_INFORMATION` only. There is no `PROCESS_VM_WRITE`, remote thread creation, DLL injection, memory patching, kernel driver, network code or anti-cheat bypass.
