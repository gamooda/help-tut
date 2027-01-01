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

1. Start the same Synergy build whose DLL files were used to derive the configuration.
2. Launch `SynergyOverlay.exe`.
3. Select **Find Synergy game**.
4. Confirm that the game and DLL layout are detected.
5. Select **Start overlay**.
6. Use F8 or Insert to show or hide the overlay.

The scanner reads entity-list chunks and falls back to individual pointer reads when a block cannot be read as a whole. It reads only the required entity fields instead of requiring a large contiguous object read. Entity snapshots refresh every 250 ms; the view matrix refreshes independently at approximately 60 Hz.

## NPC detection

Hostile types included in the supplied client DLL configuration:

- AI NPC (generic client base class)
- Antlion Guard
- Barnacle
- Manhack
- Gargantua
- Strider
- Roller Mine
- Combine Gunship

Friendly types included in the optional checkbox:

- Vortigaunt
- Barney
- NPC Puppet

The supplied client DLL does not expose a unique client RTTI class for every server NPC type. In particular, some entities use the generic AI base class. These are labelled **AI NPC** instead of being assigned an unsupported exact name. The filter is based on known client vtables; it cannot guarantee a perfect hostile/friendly split for every custom or generic AI entity.

## Overlay controls

- **Show friendly / neutral NPCs** adds the known friendly classes to the overlay.
- **2D box** draws a screen-space rectangle around the projected bounds.
- **3D box** projects the eight collision-bound corners and draws the twelve box edges. Edges are clipped against the camera near plane so that partially visible NPCs do not make the entire box disappear.
- Green boxes identify the configured hostile list; blue boxes identify the friendly list.
- The scan line reports readable entity slots, non-null pointers, client-module vtables, class matches, valid entities, and boxes currently on screen.

## Displayed data

- NPC name from the recognized client class.
- Collision-bound dimensions.
- Health and maximum health where readable and plausible.
- Active weapon when its handle resolves to a known weapon class.
- Armor remains unavailable because the supplied binaries do not establish a verified common NPC armor field.

## Internal mode

The menu explains why Internal is unavailable. Source client-plugin loading is subject to module-signature checks; the Source SDK documents that unsigned plugins are not generally accepted for signed applications. An internal build would require a Valve-signed client plugin or bypassing the signature/security restrictions. This project does not disable those checks or inject code into Synergy.

Reference: [ValveSoftware/source-sdk-2013 — Plugin module signing](https://github.com/ValveSoftware/source-sdk-2013/issues/76).

## Scope

The process handle requests `PROCESS_VM_READ | PROCESS_QUERY_INFORMATION` only. There is no `PROCESS_VM_WRITE`, remote thread creation, DLL injection, memory patching, kernel driver, network code, stealth behavior, or anti-cheat bypass.
