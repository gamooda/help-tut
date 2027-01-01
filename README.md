# SynergyOverlay 0.3.0

SynergyOverlay is a Win32/x86 application for local/co-op Synergy PvE. One `SynergyOverlay.exe` contains the menu, external read-only process reader and explicit LoadLibrary loader. `SynergyInternal.dll` is an optional x86 Direct3D9 rendering module shipped beside the executable.

## Build

Requirements: Windows 10/11 x64, Visual Studio 2022 with the Desktop development with C++ workload, CMake 3.24 or newer.

```powershell
cmake -S . -B build -A Win32
cmake --build build --config Release
```

Outputs:
- `build/Release/SynergyOverlay.exe` (x86)
- `build/Release/SynergyInternal.dll` (x86)

The package contains these binaries, `config.json`, and `README.md`.

## Modes

### External

External reads the 32-bit Synergy process with `ReadProcessMemory` and draws through a transparent layered window. The drawing surface is a persistent 32-bit premultiplied-alpha DIB; each frame updates its pixels and window position through one `UpdateLayeredWindow` call. DWM synchronization is requested after updates. The window is created once, and marker drawing does not use per-frame `SetWindowPos` or `WM_PAINT`.

A worker reads the camera matrix once per tick and samples cached NPC origin, collision bounds and netvars in the same iteration. It publishes an immutable frame snapshot without a mutex on the render path. The target worker cadence is 4 ms (250 Hz); UI/window tracking cadence is 8 ms (125 Hz target). Actual matrix ticks/sec, marker ticks/sec, matrix age, draw age and frame time are displayed in the menu. External reading is not synchronized to the game's Present call, so actual frame alignment can still vary with game/DWM scheduling.

### Internal

Internal mode uses the same EXE to load `SynergyInternal.dll` into the selected Synergy PID through a conventional, explicit `OpenProcess` + `VirtualAllocEx` + `WriteProcessMemory` + `CreateRemoteThread(LoadLibraryW)` sequence. The x86 DLL hooks the Direct3D9 `EndScene` vtable entry and draws the same projected NPC markers inside the game device. It uses the shared entity scanner, class filters, netvar extraction and projection code.

To use it:
1. Start local Synergy.
2. Launch `SynergyOverlay.exe`.
3. Select **Internal** in the mode selector.
4. Click **Inject Internal**.
5. Use the selected hotkey to toggle internal marker visibility.
6. Click **Unload Internal** to restore the original D3D9 entry and unload the module.

The module status is shown in the menu. The buttons are enabled only while Internal mode is selected. If the game exits, the target process releases its DLL.

The D3D9 hook targets the D3D9 device path. A successful build does not prove runtime compatibility with every renderer/device configuration. Test Internal in a local PvE session. If the game uses a different graphics API or D3D9 device variant, hook installation can fail and the module will not report ready.

## Common settings

- **Max distance:** 0 means unlimited; 100–20000 units otherwise. Saved in `config.json`.
- **Friendly / neutral NPCs:** shared setting for both modes.
- **Box style:** shared 2D or 3D selection.
- **Hotkey:** F8 or Insert. It toggles External visibility or Internal DLL visibility through `config.json`.
- The Internal module reloads shared settings from `config.json` while running.

## NPC projection and data

World-to-screen and AABB projection use double-precision intermediate values, validate finite coordinates and positive clip W, and clip edges against the near plane. Distant NPCs use a compact 2D fallback box to avoid unstable 3D edges. Distance filtering is applied after the cached entity scan.

NPC classification remains strict: generic `C_AI_BaseNPC` is not automatically treated as hostile. Team, class identifiers, vtable metadata and known hostile weapons are used together. Health and armor are shown only when supported class RecvTable/netvar values pass validation; unsupported or invalid values are not displayed as numeric data. Armor is not inferred from player-only offsets.

## Focus behavior

External rendering and memory reading pause while the game is minimized or another application is foreground. The SynergyOverlay menu itself is permitted as the foreground application, so the overlay is not hidden while adjusting its settings. Internal rendering occurs in the game device and stops receiving EndScene calls while the game is minimized.

## Scope and restrictions

- Only local or private co-op PvE Synergy.
- Do not use in PvP, Deathmatch, Teamplay or on servers protected by anti-cheat.
- No stealth, anti-cheat/VAC bypass, kernel drivers, network functions or remote server features.
- Internal mode is an educational comparison of rendering smoothness against External mode, not a multiplayer advantage feature.
