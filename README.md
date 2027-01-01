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
4. Check that the menu reports **DLL offsets verified**.
5. Select **Start overlay**. Use F8 or Insert to show or hide the overlay.

The project is configured for the uploaded 32-bit Synergy DLL build. Before reading entity data it validates the client and engine interface vtables and the relevant virtual method addresses. A different game build is rejected instead of being read with stale offsets.

## Verified client layout

All values below are RVAs relative to the loaded module base, unless identified as an entity-relative field.

| Item | Value |
|---|---:|
| Client entity-list interface object | `client.dll + 0x8A5314` |
| Client entity-list vtable | `client.dll + 0x742594` |
| `GetClientEntity` virtual slot | `3` |
| `GetClientEntity` implementation | `client.dll + 0x47C5F0` |
| Entity array start | `client.dll + 0x895304` |
| Entity entry stride | `0x10` |
| Highest entity index | `client.dll + 0x8A5338` |
| Absolute origin field | entity + `0x278` |

The entity list is read from the client module's array and each entry is checked against the known NPC vtable RVAs extracted from this build's RTTI. The configured classes are `C_AI_BaseNPC`, `C_NPC_AntlionGuard`, `C_NPC_Barnacle`, `C_NPC_Gargantua`, `C_NPC_Manhack`, `C_NPC_Puppet`, and `C_NPC_Vortigaunt`.

## Verified engine view layout

| Item | Value |
|---|---:|
| Engine client interface object | `engine.dll + 0x7F8E44` |
| Engine client vtable | `engine.dll + 0x604414` |
| `WorldToScreenMatrix` virtual slot | `36` |
| `WorldToScreenMatrix` implementation | `engine.dll + 0x38F7A0` |
| View-root global pointer | `engine.dll + 0x6BDB88` |
| View-root vtable validation offset | `0x34` |
| Expected view-root method | `engine.dll + 0x390390` |
| View count field | root + `0xE8` |
| View array pointer field | root + `0xDC` |
| Single-view matrix field | root + `0x9C` |
| View record stride | `0x18C` |
| Multi-view matrix adjustment | `-0x44` |

## Compatibility and verification

The offsets and vtable RVAs were derived from the supplied `client.dll` and `engine.dll` files. The executable validates selected interface pointers before use. The CI smoke test confirms application startup and menu creation, but it cannot substitute for a live test inside the user's Synergy session. NPC class coverage is limited to the RTTI classes listed above.

## Safety and scope

The application opens the game process with `PROCESS_VM_READ | PROCESS_QUERY_INFORMATION` only. It has no process-memory write operations, remote thread creation, DLL injection, hooks, kernel driver, network code, anti-cheat bypass, stealth features, or PvP functionality.
