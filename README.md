# SynergyOverlay 0.3.6

SynergyOverlay is a Win32/x86 application for local/co-op Synergy PvE. One `SynergyOverlay.exe` contains the menu, external process reader, optional input-assist features and explicit LoadLibrary loader. `SynergyInternal.dll` is an optional x86 rendering module shipped beside the executable.

## Build

Requirements: Windows 10/11, Visual Studio 2022 with the Desktop development with C++ workload, CMake 3.24 or newer.

```powershell
cmake -S . -B build -A Win32
cmake --build build --config Release
```

Outputs are `build/Release/SynergyOverlay.exe` and `build/Release/SynergyInternal.dll`, both x86. The ZIP contains those files, `config.json`, and this README.

## External

External reads 32-bit Synergy memory with `ReadProcessMemory` and draws through a transparent layered window. Default memory access is read-only; optional Auto Bhop and Aimbot send keyboard/mouse input events with `SendInput` and do not write Synergy process memory. The overlay uses a persistent 32-bit premultiplied-alpha DIB and one `UpdateLayeredWindow` call to update the pixels and position. DWM synchronization is requested after updates. The window is not repositioned unless the game client rectangle changes.

The 4 ms live worker reads the camera matrix and current NPC origin/bounds/netvars in the same tick. Full entity-list, ClientClass and RecvTable scans run on a separate worker. A new immutable NPC cache is published only after a complete successful scan; incomplete scans leave the prior cache intact. A temporary failed origin/bounds read skips that NPC for the frame rather than creating a large/default box.

The target live tick is 4 ms (250 Hz); UI/window tracking is 8 ms (125 Hz target). The menu shows matrix ticks/sec, marker ticks/sec, matrix age, draw age, frame time, maximum tick, skipped frames, full-scan time and window update time. Operations exceeding 2 ms are recorded in `SynergyOverlay.log` beside the executable. The full scan runs at idle thread priority every 2.5 seconds, yields between chunks and publishes only a completed immutable cache. It never moves or resizes the overlay window; the render thread consumes only complete projected frame snapshots. The live reader reuses the last valid bounds briefly when a transient bounds read fails; implausible bounds are rejected and an NPC is skipped when no recent valid bounds exist. Full-scan list, ClientClass/RecvTable, classification, cache-swap, draw and window-update stages are logged separately. The live reader is not synchronized to the game's Present call, so actual frame alignment can still vary with game/DWM scheduling.

## Internal

Internal mode uses the same EXE to load `SynergyInternal.dll` into the Synergy PID through an explicit `OpenProcess` + `VirtualAllocEx` + `WriteProcessMemory` + `CreateRemoteThread(LoadLibraryW)` sequence. There are no console commands, server cvar writes, `sv_cheats` changes, kernel drivers or anti-cheat bypasses.

The x86 DLL supports Direct3D9 and Direct3D9Ex factory/device paths, including late injection after the game has created its device. Initialization scans every loaded module's original `Direct3DCreate9` / `Direct3DCreate9Ex` IAT route, queries `IDirect3D9Ex` on wrapper factories, then creates one short-lived probe device through each distinct factory-vtable class. It patches the probe device's shared `Present`, `PresentEx`, `EndScene`, `Reset` and `ResetEx` vtable entries with `VirtualProtect`, restores the original page protection, and releases the probe. This is intended to hook an already-running game device when the gameoverlayrenderer wrapper shares its device-vtable class. D3D9 has no public API to enumerate existing devices, so the probe alone is not proof that the game's device was intercepted: the DLL logs each real game callback with its device/vtable address and marker count, and periodically warns when no game callbacks are observed. If a wrapper creates per-device private vtables, a different route is required; the log makes that case visible instead of reporting false success. Original factory wrappers are retained so the Steam overlay route is not deliberately bypassed. The renderer saves/restores a D3D state block and checks device cooperative state before drawing. Internal memory scanning attaches to the current 32-bit process directly, resolves `client.dll` and `engine.dll` bases in-process, and uses the same entity classification, netvars, projection and distance filter as External.

Use Internal by selecting **Internal** and pressing **Inject Internal**. Use **Unload Internal** to request hook restoration and unload. If any hook slot cannot be restored or callbacks do not quiesce, the module is deliberately left loaded rather than freed while still executing.

The Internal panel reports `hooked_present`, `hooked_presentex`, `hooked_endscene`, device vtable, Present/EndScene counts, rendered marker count, matrix validity/address/RVA, entity count, `m_fFlags`, view-offset-Z, local-player index, entity-list interface, scan state and last error. `loaded` and a successful probe-vtable patch do not prove that Synergy uses that vtable: verify that real callback counters increase while the game renders. The log names the actual device pointer and vtable for every Present/PresentEx/EndScene callback and warns when no game callback appears.

Internal settings are passed through a shared memory mapping. Diagnostics use a separate named shared-memory mapping with a validated header containing magic, version, total size, slot count and slot stride, followed by three aligned snapshots. The mapping is sized to `sizeof(Header) + 3 * sizeof(InternalDiagnostics)`; injector and DLL independently validate the mapped size and every slot address before accessing it. The active slot is published through a triple-buffered seqlock, and writes outside the mapped range are blocked and logged. The diagnostics and settings mappings use versioned 0.3.6 names and remain mapped for the complete Inject–Unload lifetime. Each slot address is calculated once from the validated header and stride, cached, and range-checked before every write. Shared settings are attached and validated before the worker starts; their view is mapped read-write because their values are read with Interlocked operations. It is never the temporary remote DLL-path buffer. Max distance, friendly NPCs, box style and visibility are synchronized live from the menu.

## Common settings

- **Max distance:** 0 means unlimited; 100–20000 units otherwise. Saved in `config.json`.
- **Friendly / neutral NPCs:** shared setting for both modes.
- **Box style:** shared 2D or 3D selection.
- **Hotkey:** F8 or Insert toggles visibility in the selected mode.
- **Auto Bhop (Space):** disabled by default. Internal reads the discovered `m_fFlags` netvar and sends a Space pulse when the local player lands while Space is held. External repeats short Space key pulses while held; it does not write game memory.
- **Aimbot:** disabled by default. Internal resolves `VEngineClient014` (with older interface fallbacks) and `VClientEntityList003` (with fallback) to find the local player and read/set view angles. External selects a hostile projected NPC box inside the screen-space FOV and moves the mouse toward it.
- **Aim FOV:** 0–180 degrees. **Show FOV circle** draws the corresponding screen-space circle in either rendering mode.
- **Target:** head estimate or chest. Head position is estimated from the upper part of collision bounds; a head bone matrix is not resolved in this version.
- **Activation:** hold left mouse button (default) or always.

## Projection and NPC data

World-to-screen and AABB projection use double-precision intermediate values, validate finite coordinates and positive clip W, and clip edges against the near plane. Distant NPCs use a compact 2D fallback box. Distance filtering is applied after the cached entity scan.

NPC classification remains strict: generic `C_AI_BaseNPC` is not automatically treated as hostile. Team, class identifiers, vtable metadata and known hostile weapons are used together. HP and ARM are shown only when supported class RecvTable/netvar values pass validation; unsupported or invalid values are not displayed as numeric data. Armor is not inferred from player-only offsets.

## Focus and restrictions

External rendering and memory reading pause while the game is minimized or another application is foreground. The SynergyOverlay menu itself is permitted as the foreground application. Internal rendering runs in the game's D3D callback and stops receiving callbacks while the game is minimized.

- Only local or private co-op PvE Synergy.
- Do not use in PvP, Deathmatch, Teamplay or on servers protected by anti-cheat.
- No stealth, anti-cheat/VAC bypass, kernel drivers, network features or server cvar commands.
- Internal mode is an educational comparison of rendering smoothness against External mode, not a multiplayer advantage feature.
- CI verifies x86 build, executable startup, menu mode switching, DLL exports and ZIP contents. It does not launch Synergy or validate runtime D3D callback counts; those must be checked in a local PvE session.


## Diagnostic logs

Log files are created automatically after the application or DLL starts. They do not need to be included in the ZIP.

- `SynergyOverlay.log` is written beside `SynergyOverlay.exe`. It records menu startup, process detection, DLL injection stages, API results, remote-thread IDs, exit codes and timeouts.
- `SynergyInternal.log` is written beside `SynergyInternal.dll`. It records DLL startup, loaded module bases and sizes, configuration offsets, ClientClass/RecvTable scan results, discovered player/interface offsets, factory routes, probe and game device vtables, every Present/PresentEx/EndScene callback, matrix state changes, marker counts and unload.
- `SynergyInternal_crash.log` is created for an unhandled exception. It contains the exception code/name, fault address, module/base/RVA, x86 registers and the last 50 lines from `SynergyInternal.log`.

If writing beside the executable or DLL is denied, the log writer falls back to `%TEMP%`. After a game crash, send all three logs. If the crash log was not created, send the two regular logs anyway.

The injection runs on a worker thread so the menu remains responsive. Each remote-thread wait has an eight-second timeout. The remote DLL-path allocation is separate from diagnostics and is retained in the target process until Unload after the loader is confirmed finished. If the remote `LoadLibraryW` thread times out, that allocation is never freed while the loader may still be reading it; it remains until the target process exits.

The DLL entry point only stores its module handle and disables thread notifications. Initialization starts through the exported `SynergyInternalStart` function after `LoadLibraryW` returns. During initialization the DLL creates and releases one temporary probe device per distinct factory-vtable class; it does not call Present on the probe. Actual render success is reported only when the game's device subsequently invokes the hooked callbacks.
