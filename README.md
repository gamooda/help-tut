# SynergyOverlay

SynergyOverlay is an external overlay educational tool for local Synergy gameplay. It is a separate Win32 process. It uses read-only process access and a transparent click-through window. It does not inject code, install hooks, patch game memory, write to the game process, or communicate over the network.

## Build

Requirements: Windows 10/11, Visual Studio 2022 with the Desktop development with C++ workload, CMake 3.24 or newer.

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
```

The executable is written to `build/Release/SynergyOverlay.exe`. Keep `config.json` next to the executable.

## Use

1. Start the same Synergy build whose DLL files were used to derive the configuration.
2. Launch `SynergyOverlay.exe`.
3. Select **Find Synergy game**.
4. Check that the menu reports **DLL layout verified**.
5. Select **Start overlay**. Use F8 or Insert to show or hide the overlay.

The app scans the client entity array on a worker thread and refreshes the view matrix separately. The UI thread only positions the overlay and draws cached markers.

## Hostile NPC filter

The whitelist currently includes the concrete client RTTI types found in the supplied client DLL:

- Antlion Guard
- Barnacle
- Manhack
- Gargantua

Friendly Vortigaunts and generic `C_AI_BaseNPC` entities are excluded. The latter is important because a generic AI base class alone cannot safely distinguish Combine soldiers from friendly NPCs. Combine and Strider are not included until a reliable client-side type discriminator is available; they are not guessed into the hostile list.

## Displayed data

- NPC name comes from the concrete client vtable.
- Box dimensions come from the entity collision bounds, not a fixed assumed height.
- Health and maximum health are shown when values pass plausibility checks.
- Weapon name is shown when the active weapon handle resolves to a known weapon vtable.
- Armor currently displays as unavailable. The supplied client DLL does not provide a verified common armor field for all NPC types, so the overlay does not invent armor values.

## Performance

Entity data is refreshed asynchronously every 250 ms. The current camera matrix is refreshed independently at approximately 60 Hz. Rendering only invalidates the overlay when marker data or position changes. Remote memory reads are not performed by the menu thread.

## Modes

External is the supported mode. Internal mode is shown as disabled because it would require in-process injection or hooks, which are outside this project's scope.

## Safety and scope

The application opens the game process with `PROCESS_VM_READ | PROCESS_QUERY_INFORMATION` only. It has no process-memory write operations, remote thread creation, DLL injection, hooks, kernel driver, network code, anti-cheat bypass, stealth features, or PvP functionality.
