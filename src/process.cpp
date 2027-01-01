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

template <typename T>
bool ReadValue(HANDLE process, std::uintptr_t address, T& value) {
    SIZE_T bytesRead = 0;
    return ReadProcessMemory(process, reinterpret_cast<LPCVOID>(address), &value, sizeof(T), &bytesRead) && bytesRead == sizeof(T);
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

bool IsHostileNpcVtable(std::uintptr_t vtable, const ProcessState& state, const Config& config) {
    if (vtable < state.clientBase) return false;
    const auto rva = static_cast<std::uint64_t>(vtable - state.clientBase);
    return std::find(config.hostileNpcVtableRvas.begin(), config.hostileNpcVtableRvas.end(), rva) != config.hostileNpcVtableRvas.end();
}

std::wstring NpcName(std::uint64_t vtableRva) {
    switch (vtableRva) {
        case 0x772694: return L"Barnacle";
        case 0x7780D4: return L"Antlion Guard";
        case 0x778FB4: return L"Manhack";
        case 0x7A0BD4: return L"Gargantua";
        default: return L"Hostile NPC";
    }
}

std::wstring WeaponName(std::uint64_t vtableRva, const Config& config) {
    if (std::find(config.weaponVtableRvas.begin(), config.weaponVtableRvas.end(), vtableRva) == config.weaponVtableRvas.end()) return {};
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

bool WorldToScreen(const Vec3& point, const float* matrix, int width, int height, POINT& result) {
    const float clipX = matrix[0] * point.x + matrix[1] * point.y + matrix[2] * point.z + matrix[3];
    const float clipY = matrix[4] * point.x + matrix[5] * point.y + matrix[6] * point.z + matrix[7];
    const float clipW = matrix[12] * point.x + matrix[13] * point.y + matrix[14] * point.z + matrix[15];

    if (!std::isfinite(clipW) || clipW < 0.01f) return false;

    const float normalizedX = clipX / clipW;
    const float normalizedY = clipY / clipW;
    if (!std::isfinite(normalizedX) || !std::isfinite(normalizedY)) return false;

    result.x = static_cast<LONG>((normalizedX + 1.0f) * 0.5f * static_cast<float>(width));
    result.y = static_cast<LONG>((1.0f - normalizedY) * 0.5f * static_cast<float>(height));

    return result.x >= -width && result.x <= width * 2 &&
           result.y >= -height && result.y <= height * 2;
}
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

    std::uintptr_t viewRoot = 0;
    if (!ReadPointer(state.handle, state.engineBase + config.engineViewRootRva, 4, viewRoot) || viewRoot == 0) return false;

    std::uintptr_t viewVtable = 0;
    if (!ReadPointer(state.handle, viewRoot, 4, viewVtable) || viewVtable == 0) return false;

    std::uintptr_t expectedMethod = 0;
    if (!ReadPointer(state.handle, viewVtable + config.viewRootVtableCheckOffset, 4, expectedMethod)) return false;
    if (expectedMethod != state.engineBase + config.viewRootExpectedMethodRva) return false;

    std::int32_t viewCount = 0;
    if (!ReadValue(state.handle, viewRoot + config.viewCountOffset, viewCount)) return false;
    if (viewCount < 0 || viewCount > 64) return false;

    std::uintptr_t matrixAddress = 0;

    if (viewCount <= 1) {
        matrixAddress = viewRoot + config.viewSingleMatrixOffset;
    } else {
        std::uintptr_t viewArray = 0;
        if (!ReadPointer(state.handle, viewRoot + config.viewArrayPointerOffset, 4, viewArray) || viewArray == 0) return false;

        const auto displacement = static_cast<std::int64_t>(static_cast<std::uint64_t>(viewCount) * config.viewRecordStride);
        const auto signedAddress = static_cast<std::int64_t>(viewArray) + displacement + config.viewMatrixArrayAdjustment;
        if (signedAddress <= 0) return false;

        matrixAddress = static_cast<std::uintptr_t>(signedAddress);
    }

    SIZE_T bytesRead = 0;
    if (!ReadProcessMemory(state.handle, reinterpret_cast<LPCVOID>(matrixAddress), matrix, sizeof(float) * 16, &bytesRead) ||
        bytesRead != sizeof(float) * 16) return false;

    bool hasMagnitude = false;
    for (int index = 0; index < 16; ++index) {
        if (!std::isfinite(matrix[index])) return false;
        if (std::abs(matrix[index]) > 0.0001f) hasMagnitude = true;
    }

    return hasMagnitude;
}

std::vector<WorldNpc> ReadHostileNpcs(const ProcessState& state, const Config& config) {
    std::vector<WorldNpc> entities;

    if (!state.handle || !state.layoutValidated || state.clientBase == 0) return entities;

    std::int32_t highestIndex = -1;
    if (!ReadValue(state.handle, state.clientBase + config.highestEntityIndexRva, highestIndex)) return entities;
    if (highestIndex < 0) return entities;

    highestIndex = std::min(highestIndex, static_cast<std::int32_t>(config.maxEntityIndex));
    const std::size_t entryCount = static_cast<std::size_t>(highestIndex) + 1;
    const std::size_t bufferSize = entryCount * static_cast<std::size_t>(config.entityStride);

    std::vector<unsigned char> entryBuffer(bufferSize);
    SIZE_T bytesRead = 0;

    if (!ReadProcessMemory(state.handle, reinterpret_cast<LPCVOID>(state.clientBase + config.entityArrayRva),
        entryBuffer.data(), bufferSize, &bytesRead) || bytesRead != bufferSize) return entities;

    std::vector<std::uintptr_t> entityPointers(entryCount, 0);

    for (std::size_t index = 0; index < entryCount; ++index) {
        const auto entryOffset = index * static_cast<std::size_t>(config.entityStride) + config.entityPointerOffset;
        if (entryOffset + sizeof(std::uint32_t) > entryBuffer.size()) continue;

        std::uint32_t pointer32 = 0;
        std::memcpy(&pointer32, entryBuffer.data() + entryOffset, sizeof(pointer32));
        entityPointers[index] = pointer32;
    }

    constexpr std::size_t objectReadSize = 0xFD4;
    std::array<unsigned char, objectReadSize> objectData{};

    for (const auto entity : entityPointers) {
        if (entity < 0x10000) continue;

        std::uint32_t vtable = 0;
        if (!ReadValue(state.handle, entity, vtable)) continue;
        if (!IsHostileNpcVtable(vtable, state, config)) continue;

        SIZE_T entityBytesRead = 0;
        if (!ReadProcessMemory(state.handle, reinterpret_cast<LPCVOID>(entity),
            objectData.data(), objectData.size(), &entityBytesRead) || entityBytesRead != objectData.size()) continue;

        if (config.originOffset + sizeof(Vec3) > objectData.size() ||
            config.collisionMinsOffset + sizeof(Vec3) > objectData.size() ||
            config.collisionMaxsOffset + sizeof(Vec3) > objectData.size() ||
            config.healthOffset + sizeof(std::int32_t) > objectData.size() ||
            config.maxHealthOffset + sizeof(std::int32_t) > objectData.size() ||
            config.activeWeaponOffset + sizeof(std::uint32_t) > objectData.size()) continue;

        WorldNpc npc;
        const auto vtableRva = static_cast<std::uint64_t>(vtable - state.clientBase);
        npc.name = NpcName(vtableRva);

        Vec3 origin{};
        Vec3 mins{};
        Vec3 maxs{};
        std::memcpy(&origin, objectData.data() + config.originOffset, sizeof(origin));
        std::memcpy(&mins, objectData.data() + config.collisionMinsOffset, sizeof(mins));
        std::memcpy(&maxs, objectData.data() + config.collisionMaxsOffset, sizeof(maxs));

        if (!std::isfinite(origin.x) || !std::isfinite(origin.y) || !std::isfinite(origin.z)) continue;
        if (!std::isfinite(mins.x) || !std::isfinite(mins.y) || !std::isfinite(mins.z)) continue;
        if (!std::isfinite(maxs.x) || !std::isfinite(maxs.y) || !std::isfinite(maxs.z)) continue;
        if (mins.x >= maxs.x || mins.y >= maxs.y || mins.z >= maxs.z) continue;
        if (maxs.z - mins.z < 4.0f || maxs.z - mins.z > 1200.0f) continue;

        npc.origin = {origin.x, origin.y, origin.z};
        npc.mins = {mins.x, mins.y, mins.z};
        npc.maxs = {maxs.x, maxs.y, maxs.z};

        std::memcpy(&npc.health, objectData.data() + config.healthOffset, sizeof(npc.health));
        std::memcpy(&npc.maxHealth, objectData.data() + config.maxHealthOffset, sizeof(npc.maxHealth));

        npc.hasHealth = npc.health >= 0 && npc.health <= 100000;
        npc.hasMaxHealth = npc.maxHealth > 0 && npc.maxHealth <= 10000;
        if (config.armorOffset != 0 && config.armorOffset + sizeof(std::int32_t) <= objectData.size()) {
            std::memcpy(&npc.armor, objectData.data() + config.armorOffset, sizeof(npc.armor));
            npc.hasArmor = npc.armor >= 0 && npc.armor <= 10000;
        }

        std::uint32_t activeWeaponHandle = 0xFFFFFFFF;
        std::memcpy(&activeWeaponHandle, objectData.data() + config.activeWeaponOffset, sizeof(activeWeaponHandle));

        if (activeWeaponHandle != 0xFFFFFFFF) {
            const std::uint32_t weaponIndex = activeWeaponHandle & 0xFFF;
            if (weaponIndex < entityPointers.size()) {
                const auto weaponEntity = entityPointers[weaponIndex];
                if (weaponEntity >= 0x10000) {
                    std::uint32_t weaponVtable = 0;
                    if (ReadValue(state.handle, weaponEntity, weaponVtable) && weaponVtable >= state.clientBase) {
                        npc.weapon = WeaponName(static_cast<std::uint64_t>(weaponVtable - state.clientBase), config);
                    }
                }
            }
        }

        entities.push_back(std::move(npc));
    }

    return entities;
}

std::vector<EntityMarker> ProjectNpcMarkers(const std::vector<WorldNpc>& entities, const float matrix[16], int width, int height) {
    std::vector<EntityMarker> markers;
    if (width <= 0 || height <= 0) return markers;

    for (const auto& entity : entities) {
        LONG left = std::numeric_limits<LONG>::max();
        LONG top = std::numeric_limits<LONG>::max();
        LONG right = std::numeric_limits<LONG>::min();
        LONG bottom = std::numeric_limits<LONG>::min();
        unsigned int projected = 0;

        for (int x = 0; x < 2; ++x) {
            for (int y = 0; y < 2; ++y) {
                for (int z = 0; z < 2; ++z) {
                    Vec3 point{
                        entity.origin[0] + (x == 0 ? entity.mins[0] : entity.maxs[0]),
                        entity.origin[1] + (y == 0 ? entity.mins[1] : entity.maxs[1]),
                        entity.origin[2] + (z == 0 ? entity.mins[2] : entity.maxs[2])
                    };

                    POINT screen{};
                    if (!WorldToScreen(point, matrix, width, height, screen)) continue;

                    left = std::min(left, screen.x);
                    top = std::min(top, screen.y);
                    right = std::max(right, screen.x);
                    bottom = std::max(bottom, screen.y);
                    ++projected;
                }
            }
        }

        if (projected < 4) continue;
        if (right <= left || bottom <= top) continue;
        if (right - left < 4 || bottom - top < 8) continue;
        if (right - left > width * 2 || bottom - top > height * 2) continue;
        if (right < 0 || left > width || bottom < 0 || top > height) continue;

        RECT bounds{left, top, right, bottom};

        std::wstring details;
        if (entity.hasHealth) {
            details = L"HP " + std::to_wstring(entity.health);
            if (entity.hasMaxHealth) details += L"/" + std::to_wstring(entity.maxHealth);
        } else {
            details = L"HP —";
        }

        details += L"  |  ARM ";
        details += entity.hasArmor ? std::to_wstring(entity.armor) : L"—";

        if (!entity.weapon.empty()) {
            if (!details.empty()) details += L"  |  ";
            details += entity.weapon;
        }

        markers.push_back({bounds, entity.name, details});
    }

    return markers;
}
