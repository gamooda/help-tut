#include "process.hpp"

#include <TlHelp32.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>
#include <utility>

namespace {
struct Vec3 {
    float x;
    float y;
    float z;
};

struct ClipPoint {
    float x;
    float y;
    float w;
};

template <typename T>
bool ReadValue(HANDLE process, std::uintptr_t address, T& value) {
    SIZE_T bytesRead = 0;
    return ReadProcessMemory(process, reinterpret_cast<LPCVOID>(address), &value, sizeof(T), &bytesRead) && bytesRead == sizeof(T);
}

bool ReadStableVector(HANDLE process, std::uintptr_t address, Vec3& value, float maximumDelta) {
    Vec3 first{};
    Vec3 second{};
    if (!ReadValue(process, address, first) || !ReadValue(process, address, second)) return false;
    if (!std::isfinite(first.x) || !std::isfinite(first.y) || !std::isfinite(first.z)) return false;
    if (!std::isfinite(second.x) || !std::isfinite(second.y) || !std::isfinite(second.z)) return false;
    if (std::abs(first.x - second.x) > maximumDelta ||
        std::abs(first.y - second.y) > maximumDelta ||
        std::abs(first.z - second.z) > maximumDelta) return false;
    value = second;
    return true;
}

bool ReadPointer(HANDLE process, std::uintptr_t address, std::uint32_t pointerSize, std::uintptr_t& value) {
    if (pointerSize == 4) {
        std::uint32_t result = 0;
        if (!ReadValue(process, address, result)) return false;
        value = result;
        return true;
    }
    if (pointerSize == 8) {
        std::uint64_t result = 0;
        if (!ReadValue(process, address, result)) return false;
        value = static_cast<std::uintptr_t>(result);
        return true;
    }
    return false;
}

bool FindModule(DWORD processId, const std::wstring& moduleName, std::uintptr_t& base, std::uint32_t& size) {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, processId);
    if (snapshot == INVALID_HANDLE_VALUE) return false;

    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool found = false;

    if (Module32FirstW(snapshot, &entry)) {
        do {
            if (_wcsicmp(entry.szModule, moduleName.c_str()) == 0) {
                base = reinterpret_cast<std::uintptr_t>(entry.modBaseAddr);
                size = entry.modBaseSize;
                found = true;
                break;
            }
        } while (Module32NextW(snapshot, &entry));
    }

    CloseHandle(snapshot);
    return found;
}

HWND FindWindowForProcess(DWORD processId) {
    struct SearchData {
        DWORD processId;
        HWND window;
    } data{processId, nullptr};

    EnumWindows([](HWND window, LPARAM parameter) -> BOOL {
        auto* search = reinterpret_cast<SearchData*>(parameter);
        DWORD owner = 0;
        GetWindowThreadProcessId(window, &owner);
        if (owner == search->processId && IsWindowVisible(window) && GetWindow(window, GW_OWNER) == nullptr) {
            search->window = window;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&data));

    return data.window;
}

bool ContainsVtable(const std::vector<std::uint64_t>& values, std::uint64_t value) {
    return std::find(values.begin(), values.end(), value) != values.end();
}

std::wstring NpcName(std::uint64_t vtableRva, std::int32_t team, std::uint64_t weaponVtableRva) {
    if (vtableRva == 0x725954) {
        if (team == 2) {
            if (weaponVtableRva == 0x7934C4 || weaponVtableRva == 0x78FEE4) return L"Metrocop";
            if (weaponVtableRva == 0x7913E4) return L"Combine Shotgunner";
            if (weaponVtableRva == 0x78A5D4 || weaponVtableRva == 0x792454 ||
                weaponVtableRva == 0x78ACD4 || weaponVtableRva == 0x790724 ||
                weaponVtableRva == 0x7A7874) return L"Combine Soldier";
            return L"Combine NPC";
        }
        if (team == 3) {
            if (weaponVtableRva != 0) return L"Rebel Soldier";
            return L"Citizen";
        }
        return L"Hostile AI";
    }

    switch (vtableRva) {
        case 0x772694: return L"Barnacle";
        case 0x7780D4: return L"Antlion Guard";
        case 0x778FB4: return L"Manhack";
        case 0x7A0BD4: return L"Gargantua";
        case 0x77B464: return L"Strider";
        case 0x779624: return L"Roller Mine";
        case 0x778974: return L"Combine Gunship";
        case 0x770914: return L"Vortigaunt";
        case 0x772D54: return L"Barney";
        case 0x7A3BD4: return L"NPC Puppet";
        default: return team == 3 ? L"Friendly NPC" : L"Hostile NPC";
    }
}

std::wstring WeaponName(std::uint64_t vtableRva, const Config& config) {
    if (!ContainsVtable(config.weaponVtableRvas, vtableRva)) return {};
    switch (vtableRva) {
        case 0x78A5D4: return L"AR2";
        case 0x792454: return L"SMG1";
        case 0x78FEE4: return L"Pistol";
        case 0x789C94: return L".357 Magnum";
        case 0x7913E4: return L"Shotgun";
        case 0x78B664: return L"Crossbow";
        case 0x790724: return L"RPG";
        case 0x78EF04: return L"Gravity Gun";
        case 0x78C714: return L"Grenade";
        case 0x791C24: return L"SLAM";
        case 0x7934C4: return L"Stun Stick";
        case 0x77F664: return L"Annabelle";
        case 0x780E74: return L"Alyx Gun";
        case 0x78BE74: return L"Crowbar";
        case 0x7A2834: return L"Bug Bait";
        case 0x7A7874: return L"Deagle";
        case 0x78ACD4: return L"MG1";
        case 0x77E644: return L"Binoculars";
        case 0x7826A4: return L"Harpoon";
        case 0x781684: return L"Citizen Package";
        case 0x781E94: return L"Citizen Suitcase";
        case 0x77DE54: return L"Cycler";
        case 0x780684: return L"Cubemap";
        case 0x78CF34: return L"HL2MP Weapon";
        case 0x7A8084: return L"Pipe";
        default: return {};
    }
}

bool IsLikelyHostileWeapon(std::uint64_t vtableRva, const Config& config) {
    if (!ContainsVtable(config.weaponVtableRvas, vtableRva)) return false;
    switch (vtableRva) {
        case 0x78A5D4:
        case 0x792454:
        case 0x78FEE4:
        case 0x7913E4:
        case 0x790724:
        case 0x7934C4:
        case 0x78ACD4:
        case 0x7A7874:
            return true;
        default:
            return false;
    }
}

bool ResolveWeapon(HANDLE process, const ProcessState& state, const Config& config,
    const std::vector<std::uint32_t>& entityPointers, const std::vector<bool>& slotRead,
    std::uintptr_t entity, std::uint64_t& weaponVtableRva, std::wstring& weaponName) {
    std::uint32_t handle = 0xFFFFFFFF;
    if (!ReadValue(process, entity + config.activeWeaponOffset, handle) || handle == 0xFFFFFFFF) return false;

    const std::uint32_t index = handle & 0xFFF;
    if (index >= entityPointers.size() || !slotRead[index]) return false;

    const auto weaponEntity = static_cast<std::uintptr_t>(entityPointers[index]);
    if (weaponEntity < 0x10000) return false;

    std::uint32_t vtable = 0;
    if (!ReadValue(process, weaponEntity, vtable)) return false;
    if (vtable < state.clientBase || vtable >= state.clientBase + state.clientSize) return false;

    weaponVtableRva = static_cast<std::uint64_t>(vtable - state.clientBase);
    weaponName = WeaponName(weaponVtableRva, config);
    return !weaponName.empty();
}

ClipPoint TransformPoint(const Vec3& point, const float* matrix) {
    return {
        matrix[0] * point.x + matrix[1] * point.y + matrix[2] * point.z + matrix[3],
        matrix[4] * point.x + matrix[5] * point.y + matrix[6] * point.z + matrix[7],
        matrix[12] * point.x + matrix[13] * point.y + matrix[14] * point.z + matrix[15]
    };
}

ClipPoint Interpolate(const ClipPoint& a, const ClipPoint& b, float t) {
    return {
        a.x + (b.x - a.x) * t,
        a.y + (b.y - a.y) * t,
        a.w + (b.w - a.w) * t
    };
}

bool ToScreen(const ClipPoint& point, int width, int height, POINT& result) {
    if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.w) || point.w < 0.01f) return false;
    const float normalizedX = point.x / point.w;
    const float normalizedY = point.y / point.w;
    if (!std::isfinite(normalizedX) || !std::isfinite(normalizedY)) return false;
    if (std::abs(normalizedX) > 8.0f || std::abs(normalizedY) > 8.0f) return false;

    result.x = static_cast<LONG>((normalizedX + 1.0f) * 0.5f * static_cast<float>(width));
    result.y = static_cast<LONG>((1.0f - normalizedY) * 0.5f * static_cast<float>(height));
    return true;
}

bool ResolveMatrixAddress(const ProcessState& state, const Config& config, std::uintptr_t viewRoot, std::uintptr_t& matrixAddress) {
    std::int32_t viewCountA = 0;
    std::int32_t viewCountB = 0;
    if (!ReadValue(state.handle, viewRoot + config.viewCountOffset, viewCountA)) return false;
    if (!ReadValue(state.handle, viewRoot + config.viewCountOffset, viewCountB)) return false;
    if (viewCountA != viewCountB || viewCountA < 1 || viewCountA > 16) return false;

    if (viewCountA == 1) {
        matrixAddress = viewRoot + config.viewSingleMatrixOffset;
        return true;
    }

    std::uintptr_t viewArrayA = 0;
    std::uintptr_t viewArrayB = 0;
    if (!ReadPointer(state.handle, viewRoot + config.viewArrayPointerOffset, 4, viewArrayA)) return false;
    if (!ReadPointer(state.handle, viewRoot + config.viewArrayPointerOffset, 4, viewArrayB)) return false;
    if (viewArrayA == 0 || viewArrayA != viewArrayB) return false;

    const auto displacement = static_cast<std::int64_t>(static_cast<std::uint64_t>(viewCountA) * config.viewRecordStride);
    const auto signedAddress = static_cast<std::int64_t>(viewArrayA) + displacement + config.viewMatrixArrayAdjustment;
    if (signedAddress <= 0) return false;

    matrixAddress = static_cast<std::uintptr_t>(signedAddress);
    return true;
}

bool ReadStableMatrixAt(HANDLE process, std::uintptr_t address, float matrix[16]) {
    SIZE_T bytesRead = 0;
    if (!ReadProcessMemory(process, reinterpret_cast<LPCVOID>(address), matrix, sizeof(float) * 16, &bytesRead) ||
        bytesRead != sizeof(float) * 16) return false;

    float xMagnitude = 0.0f;
    float yMagnitude = 0.0f;
    float wMagnitude = 0.0f;

    for (int index = 0; index < 16; ++index) {
        if (!std::isfinite(matrix[index])) return false;
    }

    for (int index = 0; index < 4; ++index) {
        xMagnitude += matrix[index] * matrix[index];
        yMagnitude += matrix[4 + index] * matrix[4 + index];
        wMagnitude += matrix[12 + index] * matrix[12 + index];
    }

    if (xMagnitude < 0.000001f || yMagnitude < 0.000001f || wMagnitude < 0.000001f) return false;
    return true;
}
}

HWND FindSynergyWindow(DWORD processId) {
    return FindWindowForProcess(processId);
}

DWORD FindSynergyProcess(const Config& config) {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return 0;

    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    std::vector<DWORD> candidates;

    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, L"synergy.exe") == 0 || _wcsicmp(entry.szExeFile, L"hl2.exe") == 0) {
                candidates.push_back(entry.th32ProcessID);
            }
        } while (Process32NextW(snapshot, &entry));
    }

    CloseHandle(snapshot);

    for (const DWORD processId : candidates) {
        std::uintptr_t clientBase = 0;
        std::uint32_t clientSize = 0;
        std::uintptr_t engineBase = 0;
        std::uint32_t engineSize = 0;

        if (!FindModule(processId, config.clientModuleName, clientBase, clientSize)) continue;
        if (!FindModule(processId, config.engineModuleName, engineBase, engineSize)) continue;
        if (FindWindowForProcess(processId)) return processId;
    }

    return 0;
}

bool AttachProcess(ProcessState& state, const Config& config) {
    CloseProcess(state);

    const DWORD processId = FindSynergyProcess(config);
    if (processId == 0) return false;

    HANDLE process = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, FALSE, processId);
    if (!process) return false;

    state.handle = process;
    state.processId = processId;
    state.gameWindow = FindWindowForProcess(processId);

    if (!FindModule(processId, config.clientModuleName, state.clientBase, state.clientSize) ||
        !FindModule(processId, config.engineModuleName, state.engineBase, state.engineSize)) {
        CloseProcess(state);
        return false;
    }

    BOOL isWow64 = FALSE;
    if (!IsWow64Process(process, &isWow64) || !isWow64) {
        CloseProcess(state);
        return false;
    }

    state.targetPointerSize = 4;

    std::int32_t highestIndex = -1;
    if (!ReadValue(process, state.clientBase + config.highestEntityIndexRva, highestIndex)) {
        CloseProcess(state);
        return false;
    }

    if (highestIndex < -1 || highestIndex > static_cast<std::int32_t>(config.maxEntityIndex)) {
        CloseProcess(state);
        return false;
    }

    std::uintptr_t viewRoot = 0;
    std::uintptr_t viewVtable = 0;
    std::uintptr_t expectedMethod = 0;
    state.layoutValidated =
        ReadPointer(state.handle, state.engineBase + config.engineViewRootRva, 4, viewRoot) &&
        viewRoot != 0 &&
        ReadPointer(state.handle, viewRoot, 4, viewVtable) &&
        viewVtable != 0 &&
        ReadPointer(state.handle, viewVtable + config.viewRootVtableCheckOffset, 4, expectedMethod) &&
        expectedMethod == state.engineBase + config.viewRootExpectedMethodRva;
    return true;
}

void CloseProcess(ProcessState& state) {
    if (state.handle) CloseHandle(state.handle);
    state = {};
}

bool ReadWorldToScreenMatrix(const ProcessState& state, const Config& config, float matrix[16]) {
    if (!state.handle || state.engineBase == 0) return false;

    std::uintptr_t viewRootA = 0;
    std::uintptr_t viewRootB = 0;
    if (!ReadPointer(state.handle, state.engineBase + config.engineViewRootRva, 4, viewRootA)) return false;
    if (!ReadPointer(state.handle, state.engineBase + config.engineViewRootRva, 4, viewRootB)) return false;
    if (viewRootA == 0 || viewRootA != viewRootB) return false;

    std::uintptr_t viewVtable = 0;
    if (!ReadPointer(state.handle, viewRootA, 4, viewVtable) || viewVtable == 0) return false;

    std::uintptr_t expectedMethod = 0;
    if (!ReadPointer(state.handle, viewVtable + config.viewRootVtableCheckOffset, 4, expectedMethod)) return false;
    if (expectedMethod != state.engineBase + config.viewRootExpectedMethodRva) return false;

    std::uintptr_t matrixAddress = 0;
    if (!ResolveMatrixAddress(state, config, viewRootA, matrixAddress)) return false;
    return ReadStableMatrixAt(state.handle, matrixAddress, matrix);
}

std::vector<WorldNpc> ReadNpcEntities(const ProcessState& state, const Config& config, bool showFriendly, ScanStats& stats) {
    std::vector<WorldNpc> entities;
    stats = {};

    if (!state.handle || !state.layoutValidated || state.clientBase == 0) return entities;

    std::int32_t highestIndex = -1;
    if (!ReadValue(state.handle, state.clientBase + config.highestEntityIndexRva, highestIndex)) return entities;
    stats.indexRead = true;
    stats.highestIndex = highestIndex;

    if (highestIndex < 0) {
        stats.entityListRead = true;
        return entities;
    }

    highestIndex = std::min(highestIndex, static_cast<std::int32_t>(config.maxEntityIndex));
    const std::size_t entryCount = static_cast<std::size_t>(highestIndex) + 1;
    std::vector<std::uint32_t> entityPointers(entryCount, 0);
    std::vector<bool> slotRead(entryCount, false);

    constexpr std::size_t chunkEntries = 256;
    for (std::size_t first = 0; first < entryCount; first += chunkEntries) {
        const std::size_t count = std::min(chunkEntries, entryCount - first);
        const std::size_t blockSize = count * static_cast<std::size_t>(config.entityStride);
        std::vector<unsigned char> block(blockSize);
        SIZE_T bytesRead = 0;
        const auto blockAddress = state.clientBase + config.entityArrayRva + first * config.entityStride;
        const bool blockOk =
            ReadProcessMemory(state.handle, reinterpret_cast<LPCVOID>(blockAddress), block.data(), blockSize, &bytesRead) &&
            bytesRead == blockSize;

        if (blockOk) {
            for (std::size_t offset = 0; offset < count; ++offset) {
                const auto pointerOffset = offset * static_cast<std::size_t>(config.entityStride) + config.entityPointerOffset;
                if (pointerOffset + sizeof(std::uint32_t) > block.size()) continue;
                std::memcpy(&entityPointers[first + offset], block.data() + pointerOffset, sizeof(std::uint32_t));
                slotRead[first + offset] = true;
                ++stats.slotsRead;
            }
        } else {
            for (std::size_t offset = 0; offset < count; ++offset) {
                std::uint32_t pointer = 0;
                const auto address = blockAddress + offset * config.entityStride + config.entityPointerOffset;
                if (!ReadValue(state.handle, address, pointer)) continue;
                entityPointers[first + offset] = pointer;
                slotRead[first + offset] = true;
                ++stats.slotsRead;
            }
        }
    }

    stats.entityListRead = stats.slotsRead > 0;

    for (std::size_t index = 0; index < entryCount; ++index) {
        if (!slotRead[index]) continue;

        const auto entity = static_cast<std::uintptr_t>(entityPointers[index]);
        if (entity < 0x10000) continue;
        ++stats.nonNullPointers;

        std::uint32_t vtable = 0;
        if (!ReadValue(state.handle, entity, vtable)) continue;
        if (vtable < state.clientBase || vtable >= state.clientBase + state.clientSize) continue;
        ++stats.moduleVtables;

        const auto vtableRva = static_cast<std::uint64_t>(vtable - state.clientBase);
        const bool genericAi = vtableRva == 0x725954;
        const bool listedFriendly = ContainsVtable(config.friendlyNpcVtableRvas, vtableRva);
        const bool listedHostile = ContainsVtable(config.hostileNpcVtableRvas, vtableRva) && !genericAi;

        if (!genericAi && !listedFriendly && !listedHostile) continue;

        std::uint8_t lifeState = 0;
        const bool hasLifeState = ReadValue(state.handle, entity + config.lifeStateOffset, lifeState);
        if (hasLifeState && lifeState != 0) continue;

        std::int32_t team = -1;
        const bool hasTeam = ReadValue(state.handle, entity + config.teamOffset, team);

        std::uint64_t weaponVtableRva = 0;
        std::wstring weaponName;
        ResolveWeapon(state.handle, state, config, entityPointers, slotRead, entity, weaponVtableRva, weaponName);

        bool friendly = listedFriendly;
        bool hostile = listedHostile;

        if (hasTeam && team == 3) {
            friendly = true;
            hostile = false;
        } else if (hasTeam && (team == 2 || genericAi)) {
            friendly = false;
            hostile = true;
        } else if (genericAi) {
            hostile = IsLikelyHostileWeapon(weaponVtableRva, config);
            friendly = false;
        }

        if (!friendly && !hostile) continue;
        if (friendly) {
            ++stats.friendlyMatches;
            if (!showFriendly) continue;
        } else {
            ++stats.hostileMatches;
        }

        Vec3 origin{};
        Vec3 mins{};
        Vec3 maxs{};
        if (!ReadStableVector(state.handle, entity + config.originOffset, origin, 48.0f)) continue;

        if (config.collisionMaxsOffset == config.collisionMinsOffset + sizeof(Vec3)) {
            struct CollisionBounds {
                Vec3 mins;
                Vec3 maxs;
            } bounds{};
            if (!ReadValue(state.handle, entity + config.collisionMinsOffset, bounds)) continue;
            mins = bounds.mins;
            maxs = bounds.maxs;
        } else {
            if (!ReadValue(state.handle, entity + config.collisionMinsOffset, mins)) continue;
            if (!ReadValue(state.handle, entity + config.collisionMaxsOffset, maxs)) continue;
        }

        if (!std::isfinite(mins.x) || !std::isfinite(mins.y) || !std::isfinite(mins.z)) continue;
        if (!std::isfinite(maxs.x) || !std::isfinite(maxs.y) || !std::isfinite(maxs.z)) continue;
        if (std::abs(origin.x) > 32768.0f || std::abs(origin.y) > 32768.0f || std::abs(origin.z) > 32768.0f) continue;
        if (std::abs(mins.x) > 2048.0f || std::abs(mins.y) > 2048.0f || std::abs(mins.z) > 2048.0f) continue;
        if (std::abs(maxs.x) > 2048.0f || std::abs(maxs.y) > 2048.0f || std::abs(maxs.z) > 2048.0f) continue;
        if (mins.x >= maxs.x || mins.y >= maxs.y || mins.z >= maxs.z) continue;
        if (maxs.z - mins.z < 4.0f || maxs.z - mins.z > 1200.0f) continue;

        WorldNpc npc;
        npc.identity = entity;
        npc.origin = {origin.x, origin.y, origin.z};
        npc.mins = {mins.x, mins.y, mins.z};
        npc.maxs = {maxs.x, maxs.y, maxs.z};
        const std::int32_t displayTeam = genericAi && hostile && team != 2 ? 0 : team;
        npc.name = NpcName(vtableRva, displayTeam, weaponVtableRva);
        npc.weapon = std::move(weaponName);
        npc.team = team;
        npc.friendly = friendly;

        if (config.healthOffset != 0 && ReadValue(state.handle, entity + config.healthOffset, npc.health)) {
            npc.hasHealth = npc.health > 0 && npc.health <= 100000;
        }

        ++stats.validEntities;
        entities.push_back(std::move(npc));
    }

    return entities;
}

std::vector<EntityMarker> ProjectNpcMarkers(const std::vector<WorldNpc>& entities, const float matrix[16], int width, int height) {
    std::vector<EntityMarker> markers;
    if (width <= 0 || height <= 0) return markers;

    constexpr float nearW = 0.01f;
    constexpr std::array<std::array<int, 2>, 12> edges{{
        {{0, 4}}, {{1, 5}}, {{2, 6}}, {{3, 7}},
        {{0, 2}}, {{1, 3}}, {{4, 6}}, {{5, 7}},
        {{0, 1}}, {{2, 3}}, {{4, 5}}, {{6, 7}}
    }};

    for (const auto& entity : entities) {
        std::array<ClipPoint, 8> clip{};
        int corner = 0;

        for (int x = 0; x < 2; ++x) {
            for (int y = 0; y < 2; ++y) {
                for (int z = 0; z < 2; ++z) {
                    Vec3 point{
                        entity.origin[0] + (x == 0 ? entity.mins[0] : entity.maxs[0]),
                        entity.origin[1] + (y == 0 ? entity.mins[1] : entity.maxs[1]),
                        entity.origin[2] + (z == 0 ? entity.mins[2] : entity.maxs[2])
                    };
                    clip[corner++] = TransformPoint(point, matrix);
                }
            }
        }

        EntityMarker marker;
        marker.identity = entity.identity;
        marker.name = entity.name;
        marker.friendly = entity.friendly;

        LONG left = std::numeric_limits<LONG>::max();
        LONG top = std::numeric_limits<LONG>::max();
        LONG right = std::numeric_limits<LONG>::min();
        LONG bottom = std::numeric_limits<LONG>::min();
        bool hasPoint = false;

        for (const auto& edge : edges) {
            ClipPoint a = clip[edge[0]];
            ClipPoint b = clip[edge[1]];

            if (!std::isfinite(a.w) || !std::isfinite(b.w) ||
                !std::isfinite(a.x) || !std::isfinite(a.y) ||
                !std::isfinite(b.x) || !std::isfinite(b.y)) continue;
            if (a.w < nearW && b.w < nearW) continue;

            if (a.w < nearW) {
                const float t = (nearW - a.w) / (b.w - a.w);
                a = Interpolate(a, b, t);
            }
            if (b.w < nearW) {
                const float t = (nearW - b.w) / (a.w - b.w);
                b = Interpolate(b, a, t);
            }

            POINT screenA{};
            POINT screenB{};
            if (!ToScreen(a, width, height, screenA) || !ToScreen(b, width, height, screenB)) continue;
            if (marker.edgeCount + 2 > marker.edges.size()) break;

            marker.edges[marker.edgeCount++] = screenA;
            marker.edges[marker.edgeCount++] = screenB;

            left = std::min(left, std::min(screenA.x, screenB.x));
            top = std::min(top, std::min(screenA.y, screenB.y));
            right = std::max(right, std::max(screenA.x, screenB.x));
            bottom = std::max(bottom, std::max(screenA.y, screenB.y));
            hasPoint = true;
        }

        if (!hasPoint || marker.edgeCount < 4) continue;
        if (right <= left || bottom <= top) continue;
        if (right - left < 3 || bottom - top < 6) continue;
        if (right - left > width * 4 || bottom - top > height * 4) continue;
        if (right < 0 || left > width || bottom < 0 || top > height) continue;

        marker.bounds = {left, top, right, bottom};

        std::wstring details;
        if (entity.hasHealth) {
            details = L"HP " + std::to_wstring(entity.health);
        } else {
            details = L"HP —";
        }

        details += L"  |  ARM —";

        if (!entity.weapon.empty()) {
            details += L"  |  ";
            details += entity.weapon;
        }

        marker.details = std::move(details);
        markers.push_back(std::move(marker));
    }

    return markers;
}
