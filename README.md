# SynergyOverlay

SynergyOverlay is an external overlay educational tool for local Synergy gameplay. It is a separate Win32 process. It does not inject code, install hooks, patch game memory, write to the game process, or communicate over the network.

## Build

Requirements: Windows 10/11, Visual Studio 2022 with the Desktop development with C++ workload, CMake 3.24 or newer.

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
```

The executable is written to `build/Release/SynergyOverlay.exe`. Keep `config.json` next to the executable.

## Use

1. Start Synergy.
2. Launch `SynergyOverlay.exe`.
3. Select **Find synergy.exe**.
4. Configure verified offsets for the exact Synergy build in `config.json`.
5. Select **Start overlay**. Use F8 or Insert to show or hide the overlay.

The project intentionally ships with zero offsets. It displays **Offsets not configured** and does not attempt entity reads until valid offsets are supplied. No offsets or signatures are guessed.

## Configuration

All addresses are module-relative. The configured module must exist in the target process.

- `entity_list_offset`: address of a pointer to the entity array.
- `view_matrix_offset`: address of the 4x4 world-to-screen matrix.
- `entity_stride`: byte distance between entity list entries.
- `entity_pointer_offset`: pointer offset inside each list entry.
- `npc_flag_offset`: 32-bit field used to identify NPC entries.
- `npc_flag_mask`: required bits in the NPC field.
- `origin_offset`: entity-relative address of three consecutive floats (X, Y, Z).
- `max_entities`: maximum number of entries to inspect.
- `pointer_size`: target pointer size, either 4 or 8.
- `npc_height`: world-space height used to construct a simple box.
- `pattern_scan_enabled`: enables optional exact/wildcard byte scanning.
- `entity_list_pattern`, `view_matrix_pattern`: space-separated hexadecimal bytes; `??` is a wildcard.
- Pattern adjustments are signed offsets applied to the matching byte location.

The generic entity layout and matrix convention must match the exact game build. Incorrect values can produce no markers or meaningless positions. The application uses `ReadProcessMemory` with `PROCESS_VM_READ | PROCESS_QUERY_INFORMATION` only.

## Safety and scope

The application is intended for local cooperative/PvE learning. It has no PvP features, anti-cheat bypass, stealth features, injection, remote threads, kernel driver, network code, or process-memory write operations.
