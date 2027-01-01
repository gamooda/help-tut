# SynergyOverlay

SynergyOverlay is a read-only external NPC overlay for local Synergy gameplay. It runs as a separate Win32 process and draws through a transparent click-through window. It does not write to game memory, inject code, install hooks, or bypass anti-cheat protections.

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
4. The transparent drawing window is created only after a valid in-game camera and supported living NPCs are available.
5. Use F8 or Insert to show or hide the overlay.

There are no Start/Stop controls. If Synergy is not running, the app keeps searching. If the game exits, it detaches and searches again.

## NPC detection

The scanner uses the client entity list, verified client vtables, life state, and team number. Generic `C_AI_BaseNPC` instances with a readable team value are treated as hostile unless their team is the Rebels/friendly team. This includes scanner NPCs that have no dedicated client-side vtable and carry no active weapon:

- NPCs with life state other than alive are ignored.
- Synergy team 2 is treated as Combine/hostile.
- Synergy team 3 is treated as Rebels/friendly and is hidden unless the friendly checkbox is enabled.
- Known concrete classes are labelled as Barnacle, Antlion Guard, Manhack, Gargantua, Strider, Roller Mine, Combine Gunship, Vortigaunt, Barney, or NPC Puppet.
- The client represents many AI entities, including Combine scanners, through the generic `C_AI_BaseNPC` class. Team 3 remains friendly; generic AI on other readable teams are included as hostile even if they have no active weapon. Specific human NPC labels are inferred from team and known weapon classes. Server-side scanner class names are not independently replicated as client RTTI, so some generic AI are labelled `Hostile AI` or `Combine NPC` rather than a guaranteed exact scanner classname.

The supplied client DLL does not expose a separate client RTTI type for every server-side NPC classname. The labels for generic AI entities are therefore based on replicated team/weapon data rather than an invented classname.

## Overlay controls

- **Show friendly / neutral NPCs** adds supported friendly NPCs to the overlay.
- **2D box** draws a screen-space rectangle around projected bounds.
- **3D box** projects the eight collision-bound corners and draws the twelve box edges. Edges are clipped against the camera near plane.
- Green boxes identify hostile NPCs; blue boxes identify friendly NPCs.
- The scan line reports readable entity slots, pointers, client-module vtables, class matches, valid living NPCs, and projected boxes.

## Stability and focus

The camera matrix is sampled independently at approximately 120 Hz. Entity snapshots refresh every 16 ms. Each entity origin is read twice and inconsistent samples are rejected. Collision mins/maxs are read together when contiguous. Screen-space smoothing was removed because it lagged behind the camera and produced box/text divergence during movement.

The overlay is visible only while the Synergy process owns the foreground window. It is hidden on Alt+Tab, when the game is minimized, or when no valid live NPC boxes are available. The transparent window is created only after in-game entities have been detected, so the main menu does not trigger overlay rendering.

## Displayed data

- NPC label based on the verified class or generic AI team/weapon classification.
- Health is shown only when a positive client-side value is available. The supplied client DLL exposes `m_iHealth` in player/player-resource data, but no verified common health field for generic `C_AI_BaseNPC`; unsupported NPCs therefore show `HP —`. A zero value does not remove the NPC box because life-state filtering is separate.
- Active weapon is shown when its entity handle resolves to a known weapon class.
- Armor displays as unavailable. The supplied client/server binaries do not establish a verified common replicated NPC armor field, so the app does not reuse a player-only offset.
- Maximum health is not displayed; the previous offset produced invalid values.

## Scope

The process handle requests `PROCESS_VM_READ | PROCESS_QUERY_INFORMATION` only. There is no `PROCESS_VM_WRITE`, remote thread creation, DLL injection, memory patching, kernel driver, network code, stealth behavior, or anti-cheat bypass.
