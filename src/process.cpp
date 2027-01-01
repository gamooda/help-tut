#include "process.hpp"

#include <TlHelp32.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>
#include <utility>
#include <unordered_map>
#include <unordered_set>
#include <cctype>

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
        return L"NPC";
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
    std::uintptr_t entity, std::uint64_t activeWeaponOffset,
    std::uint64_t& weaponVtableRva, std::wstring& weaponName) {
    std::uint32_t handle = 0xFFFFFFFF;
    if (activeWeaponOffset == 0 || !ReadValue(process, entity + activeWeaponOffset, handle) || handle == 0xFFFFFFFF) return false;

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
    std::array<float, 16> first{};
    std::array<float, 16> second{};
    bool matched = false;

    for (int attempt = 0; attempt < 4; ++attempt) {
        SIZE_T firstRead = 0;
        SIZE_T secondRead = 0;
        if (!ReadProcessMemory(process, reinterpret_cast<LPCVOID>(address), first.data(), sizeof(first), &firstRead) ||
            firstRead != sizeof(first)) continue;
        if (!ReadProcessMemory(process, reinterpret_cast<LPCVOID>(address), second.data(), sizeof(second), &secondRead) ||
            secondRead != sizeof(second)) continue;
        if (std::memcmp(first.data(), second.data(), sizeof(first)) == 0) {
            matched = true;
            break;
        }
    }

    if (!matched) return false;

    float xMagnitude = 0.0f;
    float yMagnitude = 0.0f;
    float wMagnitude = 0.0f;

    for (int index = 0; index < 16; ++index) {
        if (!std::isfinite(second[index])) return false;
    }

    for (int index = 0; index < 4; ++index) {
        xMagnitude += second[index] * second[index];
        yMagnitude += second[4 + index] * second[4 + index];
        wMagnitude += second[12 + index] * second[12 + index];
    }

    if (xMagnitude < 0.000001f || yMagnitude < 0.000001f || wMagnitude < 0.000001f) return false;
    std::copy(second.begin(), second.end(), matrix);
    return true;
}
struct ClientClassInfo {
    std::string networkName;
    NetvarOffsets offsets;
};

bool IsModuleAddress(const ProcessState& state, std::uintptr_t address, std::size_t size = 1) {
    return address >= state.clientBase &&
        address <= state.clientBase + state.clientSize &&
        size <= state.clientBase + state.clientSize - address;
}

bool ReadRemoteString(HANDLE process, std::uintptr_t address, std::string& value, std::size_t maxLength = 128) {
    value.clear();
    if (address < 0x10000 || maxLength == 0) return false;

    std::array<char, 128> buffer{};
    const std::size_t requested = std::min(maxLength, buffer.size());
    SIZE_T bytesRead = 0;
    if (ReadProcessMemory(process, reinterpret_cast<LPCVOID>(address), buffer.data(), requested, &bytesRead) && bytesRead > 0) {
        for (std::size_t index = 0; index < bytesRead; ++index) {
            const unsigned char character = static_cast<unsigned char>(buffer[index]);
            if (character == 0) return !value.empty();
            if (character < 32 || character > 126) return false;
            value.push_back(static_cast<char>(character));
        }
        return false;
    }

    for (std::size_t index = 0; index < maxLength; ++index) {
        char character = 0;
        if (!ReadValue(process, address + index, character)) return false;
        const unsigned char valueByte = static_cast<unsigned char>(character);
        if (valueByte == 0) return !value.empty();
        if (valueByte < 32 || valueByte > 126) return false;
        value.push_back(character);
    }
    return false;
}

std::string NormalizeClassName(std::string value) {
    if (value.rfind(".?AV", 0) == 0 || value.rfind(".?AU", 0) == 0) value.erase(0, 4);
    if (value.rfind("??_R0?AV", 0) == 0 || value.rfind("??_R0?AU", 0) == 0) {
        const auto marker = value.find("@@", 8);
        if (marker != std::string::npos) value = value.substr(8, marker - 8);
    }
    while (value.size() >= 2 && value.substr(value.size() - 2) == "@@") value.resize(value.size() - 2);
    std::transform(value.begin(), value.end(), value.begin(),
        [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
    return value;
}

bool IsHostileClassName(const std::string& value) {
    const std::string name = NormalizeClassName(value);
    constexpr std::array<const char*, 18> tokens{{
        "scanner", "cityscanner", "npc_cscanner", "manhack", "strider",
        "metropolice", "combine", "antlion", "barnacle", "gunship",
        "rollermine", "roller_mine", "gargantua", "hunter", "zombie",
        "headcrab", "antlionguard", "helicopter"
    }};
    return std::any_of(tokens.begin(), tokens.end(), [&](const char* token) {
        return name.find(token) != std::string::npos;
    });
}

bool IsFriendlyClassName(const std::string& value) {
    const std::string name = NormalizeClassName(value);
    constexpr std::array<const char*, 5> tokens{{
        "citizen", "rebel", "barney", "vortigaunt", "alyx"
    }};
    return std::any_of(tokens.begin(), tokens.end(), [&](const char* token) {
        return name.find(token) != std::string::npos;
    });
}

std::wstring ClassLabel(const std::string& value) {
    const std::string name = NormalizeClassName(value);
    if (name.find("scanner") != std::string::npos) return L"City Scanner";
    if (name.find("manhack") != std::string::npos) return L"Manhack";
    if (name.find("metropolice") != std::string::npos) return L"Metrocop";
    if (name.find("antlionguard") != std::string::npos) return L"Antlion Guard";
    if (name.find("antlion") != std::string::npos) return L"Antlion";
    if (name.find("barnacle") != std::string::npos) return L"Barnacle";
    if (name.find("gunship") != std::string::npos) return L"Combine Gunship";
    if (name.find("rollermine") != std::string::npos || name.find("roller_mine") != std::string::npos) return L"Roller Mine";
    if (name.find("strider") != std::string::npos) return L"Strider";
    if (name.find("gargantua") != std::string::npos) return L"Gargantua";
    if (name.find("combine") != std::string::npos) return L"Combine NPC";
    std::string label = value;
    if (label.rfind("C_", 0) == 0) label.erase(0, 2);
    std::replace(label.begin(), label.end(), '_', ' ');
    return std::wstring(label.begin(), label.end());
}

bool ValidateClientClassNode(HANDLE process, std::uintptr_t node) {
    if (node < 0x10000) return false;
    std::uintptr_t namePointer = 0;
    std::uintptr_t table = 0;
    if (!ReadPointer(process, node + 0x08, 4, namePointer) ||
        !ReadPointer(process, node + 0x0C, 4, table)) return false;

    std::string networkName;
    if (!ReadRemoteString(process, namePointer, networkName, 96)) return false;
    if (networkName.empty() || networkName.size() > 80) return false;
    if (table < 0x10000) return false;

    std::uintptr_t props = 0;
    std::uintptr_t tableNamePointer = 0;
    std::int32_t propCount = 0;
    if (!ReadPointer(process, table, 4, props) ||
        !ReadValue(process, table + 0x04, propCount) ||
        !ReadPointer(process, table + 0x0C, 4, tableNamePointer)) return false;
    if (propCount < 0 || propCount > 2048) return false;

    std::string tableName;
    if (!ReadRemoteString(process, tableNamePointer, tableName, 96)) return false;
    return tableName.rfind("DT_", 0) == 0 && (propCount == 0 || props >= 0x10000);
}

bool FindClientInterfaceRegistry(HANDLE process, const ProcessState& state, const Config& config,
    std::uintptr_t& registryAddress) {
    std::uint32_t ntOffset = 0;
    if (ReadValue(process, state.clientBase + 0x3C, ntOffset) && ntOffset < state.clientSize - 0x100) {
        std::uint16_t optionalMagic = 0;
        if (ReadValue(process, state.clientBase + ntOffset + 0x18, optionalMagic) && optionalMagic == 0x10B) {
            std::uint32_t exportRva = 0;
            if (ReadValue(process, state.clientBase + ntOffset + 0x18 + 0x60, exportRva) &&
                exportRva != 0 && exportRva < state.clientSize) {
                std::uint32_t nameCount = 0;
                std::uint32_t functionsRva = 0;
                std::uint32_t namesRva = 0;
                std::uint32_t ordinalsRva = 0;
                if (ReadValue(process, state.clientBase + exportRva + 0x18, nameCount) &&
                    ReadValue(process, state.clientBase + exportRva + 0x1C, functionsRva) &&
                    ReadValue(process, state.clientBase + exportRva + 0x20, namesRva) &&
                    ReadValue(process, state.clientBase + exportRva + 0x24, ordinalsRva) &&
                    nameCount <= 4096) {
                    for (std::uint32_t index = 0; index < nameCount; ++index) {
                        std::uint32_t nameRva = 0;
                        std::uint16_t ordinal = 0;
                        if (!ReadValue(process, state.clientBase + namesRva + index * 4, nameRva) ||
                            !ReadValue(process, state.clientBase + ordinalsRva + index * 2, ordinal)) continue;
                        std::string exportName;
                        if (!ReadRemoteString(process, state.clientBase + nameRva, exportName, 96) ||
                            exportName != "CreateInterface") continue;

                        std::uint32_t functionRva = 0;
                        if (!ReadValue(process, state.clientBase + functionsRva + ordinal * 4, functionRva) ||
                            functionRva == 0 || functionRva >= state.clientSize) break;

                        std::array<std::uint8_t, 96> code{};
                        SIZE_T codeRead = 0;
                        if (!ReadProcessMemory(process, reinterpret_cast<LPCVOID>(state.clientBase + functionRva),
                            code.data(), code.size(), &codeRead)) break;

                        for (std::size_t offset = 0; offset + 6 <= codeRead; ++offset) {
                            if (code[offset] == 0x8B && code[offset + 1] == 0x3D) {
                                std::uint32_t address = 0;
                                std::memcpy(&address, code.data() + offset + 2, sizeof(address));
                                if (IsModuleAddress(state, address, 4)) {
                                    registryAddress = address;
                                    return true;
                                }
                            }
                        }
                        break;
                    }
                }
            }
        }
    }

    if (config.clientInterfaceRegistryRva == 0) return false;
    registryAddress = state.clientBase + config.clientInterfaceRegistryRva;
    return IsModuleAddress(state, registryAddress, 4);
}

bool ResolveClientInterfaceObject(HANDLE process, const ProcessState& state,
    std::uintptr_t registryAddress, std::uintptr_t& objectAddress) {
    std::uintptr_t node = 0;
    if (!ReadPointer(process, registryAddress, 4, node)) return false;

    for (int index = 0; index < 512 && node >= 0x10000; ++index) {
        std::uintptr_t factory = 0;
        std::uintptr_t namePointer = 0;
        std::uintptr_t next = 0;
        if (!ReadPointer(process, node, 4, factory) ||
            !ReadPointer(process, node + 0x04, 4, namePointer) ||
            !ReadPointer(process, node + 0x08, 4, next)) return false;

        std::string interfaceName;
        if (ReadRemoteString(process, namePointer, interfaceName, 96) &&
            interfaceName.rfind("VClient0", 0) == 0 &&
            IsModuleAddress(state, factory)) {
            std::array<std::uint8_t, 48> code{};
            SIZE_T codeRead = 0;
            if (ReadProcessMemory(process, reinterpret_cast<LPCVOID>(factory), code.data(),
                code.size(), &codeRead)) {
                for (std::size_t offset = 0; offset + 5 <= codeRead; ++offset) {
                    if (code[offset] != 0xB8) continue;
                    std::uint32_t instance = 0;
                    std::memcpy(&instance, code.data() + offset + 1, sizeof(instance));
                    const std::size_t end = std::min<std::size_t>(codeRead, offset + 16);
                    const bool returns = std::find(code.begin() + static_cast<std::ptrdiff_t>(offset + 5),
                        code.begin() + static_cast<std::ptrdiff_t>(end), 0xC3) !=
                        code.begin() + static_cast<std::ptrdiff_t>(end);
                    if (returns && IsModuleAddress(state, instance, 4)) {
                        std::uintptr_t vtable = 0;
                        std::uintptr_t getAllClasses = 0;
                        if (ReadPointer(process, instance, 4, vtable) &&
                            IsModuleAddress(state, vtable, 9 * 4) &&
                            ReadPointer(process, vtable + 8 * 4, 4, getAllClasses) &&
                            IsModuleAddress(state, getAllClasses)) {
                            objectAddress = instance;
                            return true;
                        }
                    }
                }
            }
        }
        if (next == node) break;
        node = next;
    }

    return false;
}

std::uintptr_t ReadClientClassHead(HANDLE process, const ProcessState& state,
    const Config& config, std::uintptr_t interfaceObject) {
    std::uintptr_t vtable = 0;
    std::uintptr_t method = 0;
    if (!ReadPointer(process, interfaceObject, 4, vtable) ||
        !ReadPointer(process, vtable + 8 * 4, 4, method)) return 0;

    std::array<std::uint8_t, 96> code{};
    SIZE_T codeRead = 0;
    if (!ReadProcessMemory(process, reinterpret_cast<LPCVOID>(method), code.data(),
        code.size(), &codeRead)) return 0;

    for (std::size_t offset = 0; offset + 5 <= codeRead; ++offset) {
        std::size_t operandOffset = 0;
        if (code[offset] == 0xA1) {
            operandOffset = offset + 1;
        } else if (code[offset] == 0x8B &&
            (code[offset + 1] == 0x05 || code[offset + 1] == 0x0D || code[offset + 1] == 0x15)) {
            operandOffset = offset + 2;
        } else {
            continue;
        }

        std::uint32_t globalAddress = 0;
        std::memcpy(&globalAddress, code.data() + operandOffset, sizeof(globalAddress));
        if (!IsModuleAddress(state, globalAddress, 4)) continue;

        std::uintptr_t head = 0;
        if (!ReadPointer(process, globalAddress, 4, head) || head < 0x10000) continue;
        std::uintptr_t candidate = head;
        for (int index = 0; index < 8 && candidate >= 0x10000; ++index) {
            if (ValidateClientClassNode(process, candidate)) return head;
            std::uintptr_t next = 0;
            if (!ReadPointer(process, candidate + 0x10, 4, next) || next == candidate) break;
            candidate = next;
        }
    }

    return 0;
}

void StoreNetvar(NetvarOffsets& offsets, const std::string& name, std::uint32_t value) {
    if (name == "m_iHealth" && offsets.health == 0) offsets.health = value;
    else if (name == "m_iMaxHealth" && offsets.maxHealth == 0) offsets.maxHealth = value;
    else if (name == "m_lifeState" && offsets.lifeState == 0) offsets.lifeState = value;
    else if (name == "m_iTeamNum" && offsets.team == 0) offsets.team = value;
    else if (name == "m_hActiveWeapon" && offsets.activeWeapon == 0) offsets.activeWeapon = value;
    else if ((name == "m_ArmorValue" || name == "m_iArmor") && offsets.armor == 0) offsets.armor = value;
}

void CollectRecvProps(HANDLE process, std::uintptr_t table, std::uint32_t baseOffset,
    NetvarOffsets& offsets, std::unordered_set<std::uintptr_t>& visited, int depth) {
    if (table < 0x10000 || depth > 8 || !visited.insert(table).second) return;

    std::uintptr_t props = 0;
    std::int32_t propCount = 0;
    if (!ReadPointer(process, table, 4, props) ||
        !ReadValue(process, table + 0x04, propCount) ||
        propCount < 0 || propCount > 2048 || (propCount > 0 && props < 0x10000)) return;

    for (std::int32_t index = 0; index < propCount; ++index) {
        const std::uintptr_t prop = props + static_cast<std::uintptr_t>(index) * 0x3C;
        std::uintptr_t namePointer = 0;
        std::uintptr_t childTable = 0;
        std::int32_t localOffset = 0;
        if (!ReadPointer(process, prop, 4, namePointer) ||
            !ReadPointer(process, prop + 0x28, 4, childTable) ||
            !ReadValue(process, prop + 0x2C, localOffset)) continue;

        std::string name;
        if (ReadRemoteString(process, namePointer, name, 96) &&
            localOffset >= 0 && localOffset <= 0x10000) {
            StoreNetvar(offsets, name, baseOffset + static_cast<std::uint32_t>(localOffset));
        }

        if (childTable >= 0x10000 && localOffset >= 0 && localOffset <= 0x10000) {
            CollectRecvProps(process, childTable, baseOffset + static_cast<std::uint32_t>(localOffset),
                offsets, visited, depth + 1);
        }
    }
}

std::unordered_map<std::string, ClientClassInfo> ReadClientClassMetadata(
    HANDLE process, const ProcessState& state, const Config& config, ScanStats& stats) {
    std::unordered_map<std::string, ClientClassInfo> result;
    std::uintptr_t registry = 0;
    std::uintptr_t interfaceObject = 0;
    if (!FindClientInterfaceRegistry(process, state, config, registry) ||
        !ResolveClientInterfaceObject(process, state, registry, interfaceObject)) return result;

    const std::uintptr_t head = ReadClientClassHead(process, state, interfaceObject);
    if (head < 0x10000) return result;

    std::unordered_set<std::uintptr_t> visitedClasses;
    std::uintptr_t current = head;
    for (int index = 0; index < 1024 && current >= 0x10000; ++index) {
        if (!visitedClasses.insert(current).second) break;
        std::uintptr_t namePointer = 0;
        std::uintptr_t table = 0;
        std::uintptr_t next = 0;
        if (!ReadPointer(process, current + 0x08, 4, namePointer) ||
            !ReadPointer(process, current + 0x0C, 4, table) ||
            !ReadPointer(process, current + 0x10, 4, next)) break;

        std::string networkName;
        if (ReadRemoteString(process, namePointer, networkName, 96) && table >= 0x10000) {
            ClientClassInfo info;
            info.networkName = networkName;
            std::unordered_set<std::uintptr_t> visitedTables;
            CollectRecvProps(process, table, 0, info.offsets, visitedTables, 0);
            result[NormalizeClassName(networkName)] = std::move(info);
            ++stats.clientClasses;
        }

        if (next == current) break;
        current = next;
    }

    for (const auto& entry : result) {
        if (entry.second.offsets.health != 0) ++stats.netvarHealth;
        if (entry.second.offsets.armor != 0) ++stats.netvarArmor;
    }
    return result;
}

std::string ReadRttiClassName(HANDLE process, const ProcessState& state, std::uintptr_t vtable) {
    if (vtable < state.clientBase + 4 || vtable >= state.clientBase + state.clientSize) return {};
    std::uintptr_t locator = 0;
    std::uintptr_t typeDescriptor = 0;
    if (!ReadPointer(process, vtable - 4, 4, locator) ||
        !IsModuleAddress(state, locator, 0x10) ||
        !ReadPointer(process, locator + 0x0C, 4, typeDescriptor)) return {};

    std::string decorated;
    if (!ReadRemoteString(process, typeDescriptor + 8, decorated, 128)) return {};
    return NormalizeClassName(decorated);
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

std::vector<CachedNpc> ScanNpcEntities(const ProcessState& state, const Config& config,
    bool showFriendly, ScanStats& stats) {
    std::vector<CachedNpc> cached;
    stats = {};

    if (!state.handle || !state.layoutValidated || state.clientBase == 0) return cached;

    std::int32_t highestIndex = -1;
    if (!ReadValue(state.handle, state.clientBase + config.highestEntityIndexRva, highestIndex)) return cached;
    stats.indexRead = true;
    stats.highestIndex = highestIndex;

    const std::int32_t scanHighest = std::max(highestIndex, static_cast<std::int32_t>(config.maxEntityIndex));
    if (scanHighest < 0) {
        stats.entityListRead = true;
        return cached;
    }

    const std::size_t entryCount = static_cast<std::size_t>(
        std::min(scanHighest, static_cast<std::int32_t>(config.maxEntityIndex))) + 1;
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
    auto classMetadata = ReadClientClassMetadata(state.handle, state, config, stats);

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

        const std::string rttiName = ReadRttiClassName(state.handle, state, vtable);
        const auto classIt = classMetadata.find(rttiName);
        const bool hasClientClass = classIt != classMetadata.end();
        const std::string networkName = hasClientClass ? classIt->second.networkName : rttiName;
        const bool classHostile = IsHostileClassName(networkName);
        const bool classFriendly = IsFriendlyClassName(networkName);
        const bool recognizedClass = genericAi || listedFriendly || listedHostile ||
            classHostile || classFriendly;

        const NetvarOffsets classOffsets = hasClientClass ? classIt->second.offsets : NetvarOffsets{};
        const std::uint64_t teamOffset = classOffsets.team != 0 ? classOffsets.team : config.teamOffset;
        const std::uint64_t lifeStateOffset = classOffsets.lifeState != 0 ? classOffsets.lifeState : config.lifeStateOffset;
        const std::uint64_t activeWeaponOffset = classOffsets.activeWeapon != 0 ?
            classOffsets.activeWeapon : config.activeWeaponOffset;

        std::int32_t team = -1;
        const bool hasTeam = teamOffset != 0 && ReadValue(state.handle, entity + teamOffset, team);
        const bool teamHostile = hasTeam && team == 2;
        const bool teamFriendly = hasTeam && team == 3;

        if (!recognizedClass && !teamHostile && !(showFriendly && teamFriendly)) continue;
        if (recognizedClass) ++stats.classMatches;
        if (teamHostile || teamFriendly) ++stats.teamMatches;

        std::uint8_t lifeState = 0;
        if (lifeStateOffset != 0) {
            if (!ReadValue(state.handle, entity + lifeStateOffset, lifeState) || lifeState != 0) continue;
        }
        ++stats.lifeStatePassed;

        std::uint64_t weaponVtableRva = 0;
        std::wstring weaponName;
        ResolveWeapon(state.handle, state, config, entityPointers, slotRead,
            entity, activeWeaponOffset, weaponVtableRva, weaponName);

        bool friendly = listedFriendly || classFriendly;
        bool hostile = listedHostile || classHostile;

        if (teamHostile) {
            friendly = false;
            hostile = true;
        } else if (teamFriendly) {
            friendly = true;
            hostile = false;
        } else if (genericAi && !friendly && !hostile) {
            hostile = IsLikelyHostileWeapon(weaponVtableRva, config);
        }

        if (!friendly && !hostile) continue;
        if (friendly) {
            ++stats.friendlyMatches;
            if (!showFriendly) continue;
        } else {
            ++stats.hostileMatches;
        }

        CachedNpc entry;
        entry.identity = entity;
        entry.vtableRva = vtableRva;
        entry.className = networkName;
        entry.team = team;
        entry.friendly = friendly;
        entry.weapon = std::move(weaponName);
        entry.netvars = classOffsets;
        entry.name = classHostile ? ClassLabel(networkName) : NpcName(vtableRva,
            genericAi && hostile && team != 2 ? 2 : team, weaponVtableRva);
        cached.push_back(std::move(entry));
    }

    return cached;
}

std::vector<WorldNpc> ReadCachedNpcSnapshots(const ProcessState& state, const Config& config,
    const std::vector<CachedNpc>& cached, ScanStats& stats) {
    std::vector<WorldNpc> entities;
    entities.reserve(cached.size());
    stats.lifeStatePassed = 0;
    stats.bboxPassed = 0;
    stats.validEntities = 0;

    if (!state.handle) return entities;

    for (const auto& entry : cached) {
        std::uint32_t currentVtable = 0;
        if (!ReadValue(state.handle, entry.identity, currentVtable) ||
            currentVtable < state.clientBase || currentVtable >= state.clientBase + state.clientSize ||
            static_cast<std::uint64_t>(currentVtable - state.clientBase) != entry.vtableRva) continue;

        const std::uint64_t lifeStateOffset = entry.netvars.lifeState != 0 ?
            entry.netvars.lifeState : config.lifeStateOffset;
        std::uint8_t lifeState = 0;
        if (lifeStateOffset != 0 &&
            (!ReadValue(state.handle, entry.identity + lifeStateOffset, lifeState) || lifeState != 0)) continue;
        ++stats.lifeStatePassed;

        Vec3 origin{};
        Vec3 mins{};
        Vec3 maxs{};
        if (!ReadValue(state.handle, entry.identity + config.originOffset, origin)) continue;
        if (!ReadValue(state.handle, entry.identity + config.collisionMinsOffset, mins)) continue;
        if (!ReadValue(state.handle, entry.identity + config.collisionMaxsOffset, maxs)) continue;

        if (!std::isfinite(origin.x) || !std::isfinite(origin.y) || !std::isfinite(origin.z)) continue;
        if (!std::isfinite(mins.x) || !std::isfinite(mins.y) || !std::isfinite(mins.z)) continue;
        if (!std::isfinite(maxs.x) || !std::isfinite(maxs.y) || !std::isfinite(maxs.z)) continue;
        if (mins.x >= maxs.x || mins.y >= maxs.y || mins.z >= maxs.z) continue;
        const float height = maxs.z - mins.z;
        if (height < 0.25f || height > 2000.0f) continue;
        ++stats.bboxPassed;

        WorldNpc npc;
        npc.identity = entry.identity;
        npc.origin = {origin.x, origin.y, origin.z};
        npc.mins = {mins.x, mins.y, mins.z};
        npc.maxs = {maxs.x, maxs.y, maxs.z};
        npc.name = entry.name;
        npc.weapon = entry.weapon;
        npc.team = entry.team;
        npc.friendly = entry.friendly;

        if (entry.netvars.health != 0 &&
            ReadValue(state.handle, entry.identity + entry.netvars.health, npc.health)) {
            npc.hasHealth = npc.health >= 0 && npc.health <= 100000;
        }
        if (entry.netvars.maxHealth != 0 &&
            ReadValue(state.handle, entry.identity + entry.netvars.maxHealth, npc.maxHealth)) {
            npc.hasMaxHealth = npc.maxHealth > 0 && npc.maxHealth <= 100000;
        }
        if (entry.netvars.armor != 0 &&
            ReadValue(state.handle, entry.identity + entry.netvars.armor, npc.armor)) {
            npc.hasArmor = npc.armor >= 0 && npc.armor <= 100000;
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
        if (right - left < 1 || bottom - top < 2) continue;
        if (right - left > width * 4 || bottom - top > height * 4) continue;
        if (right < 0 || left > width || bottom < 0 || top > height) continue;

        marker.bounds = {left, top, right, bottom};

        std::wstring details;
        if (entity.hasHealth) {
            details = L"HP " + std::to_wstring(entity.health);
            if (entity.hasMaxHealth) details += L"/" + std::to_wstring(entity.maxHealth);
        } else {
            details = L"HP —";
        }

        if (entity.hasArmor) {
            details += L"  |  ARM " + std::to_wstring(entity.armor);
        }

        if (!entity.weapon.empty()) {
            details += L"  |  ";
            details += entity.weapon;
        }

        marker.details = std::move(details);
        markers.push_back(std::move(marker));
    }

    return markers;
}
