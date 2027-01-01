# SynergyOverlay 0.1.9

SynergyOverlay is a read-only external NPC overlay for local Synergy gameplay. It runs as a separate Win32 process and reads the game process with `ReadProcessMemory`. It does not inject code, call functions inside the game process, write game memory, install hooks, or bypass anti-cheat protections.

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
3. The app detects Synergy automatically and starts its read-only scanner.
4. The transparent drawing window appears when a valid game camera and supported live NPCs are available.
5. Use F8 or Insert to show or hide the overlay.

The overlay stays positioned over the Synergy client area while the game window exists and is not minimized. It is not hidden just because another application receives keyboard focus. The overlay does not activate on mouse interaction.

## Live update pipeline

- The entity list and NPC class/team checks run every 500 ms.
- The scan covers the configured entity-list capacity, indices 0 through 4095, even when the current highest index is lower.
- Found NPC addresses and their per-class netvar offsets are cached.
- Every worker iteration, targeted at 8 ms, reads the cached entities' origin, collision bounds, life state, health and armor, alongside the view matrix.
- The view matrix is read twice and accepted only when the two consecutive buffers match.
- Screen-space smoothing is disabled; boxes use the latest position and matrix snapshot.
- The UI timer updates the overlay window at approximately 60 Hz.

The game renderer and the external process do not share a frame fence. Double-reading the matrix prevents accepting a torn buffer when the two reads disagree, but does not synchronize the overlay to the game's Present call.

## NPC classification

The scanner uses the client entity list, vtable/RTTI data, the client `ClientClass` list and network table names, plus the replicated team number.

- Team 2 is treated as hostile.
- Team 3 is treated as friendly.
- Network class names containing Scanner, CityScanner, Manhack, Strider, Metropolice, Combine, Antlion, Barnacle, Gunship, RollerMine and related hostile class identifiers are treated as hostile.
- Known concrete vtables remain supported as a fallback.
- Generic `C_AI_BaseNPC` is not automatically treated as hostile. Without a hostile class identifier or team 2, it still requires a known hostile weapon.
- Unknown and neutral AI are not classified as enemies merely because they use the generic AI vtable.

The class list is found through the client DLL's exported interface registry. The interface object and `GetAllClasses` method are resolved by reading the module's memory and parsing its code/data references. No remote function is executed. `ClientClass` and nested `RecvTable/RecvProp` structures are traversed with pointer, count and depth checks.

The supplied client DLL does not expose a unique client-side class name for every server-side NPC. If a server-only class such as a particular Scanner variant is represented client-side only as generic AI, its network name may not distinguish it from other AI. In that case it still requires a team or known hostile-weapon confirmation.

## Netvars and displayed data

Netvar offsets are discovered per ClientClass by traversing its RecvTable tree. The scanner looks for:

- `m_iHealth`
- `m_iMaxHealth`
- `m_lifeState`
- `m_iTeamNum`
- `m_hActiveWeapon`
- `m_ArmorValue` or `m_iArmor`

Health is read only when the matched class's RecvTable exposes `m_iHealth`. Maximum health is shown when `m_iMaxHealth` is also available. The scanner does not reuse a player-only health offset for generic NPCs.

Armor is shown only when the matched class exposes an armor property. NPCs without an armor netvar do not display an ARM field. No player-only armor offset is applied to them. If a health read fails or returns an invalid value, the label displays `HP —`.

## Collision bounds and projection

Origin and collision bounds use the configured entity offsets. Invalid, non-finite, inverted or extreme bounds are rejected. The minimum vertical size threshold is 0.25 world units, so small Scanner bounds are not removed by the former 4-unit cutoff. Projection clips box edges against the camera near plane and keeps small distant screen-space boxes.

The scan status reports slots, non-null pointers, module vtables, class matches, team matches, life-state passes, valid bounding boxes, hostile/friendly matches, visible entities, projected boxes, ClientClass count and the number of classes exposing health/armor netvars.

## Window and DPI behavior

The overlay uses `WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE`, returns `HTTRANSPARENT` for `WM_NCHITTEST`, and returns `MA_NOACTIVATE` for `WM_MOUSEACTIVATE`.

A Per-Monitor V2 DPI manifest is embedded in the executable. The overlay bounds are calculated from `GetClientRect` and `ClientToScreen` in the process's per-monitor DPI context.

## Scope

The process handle requests `PROCESS_VM_READ | PROCESS_QUERY_INFORMATION` only. There is no `PROCESS_VM_WRITE`, remote thread creation, DLL injection, memory patching, kernel driver, network code, or anti-cheat bypass.
