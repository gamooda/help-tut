#include "process.hpp"

#include <TlHelp32.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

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

bool ValidateLayout(const ProcessState& state, const Config& config) {
    std::uintptr_t clientVtable = 0;
    if (!ReadPointer(state.handle, state.clientBase + config.entityListInterfaceRva, 4, clientVtable)) return false;
    if (clientVtable != state.clientBase + config.entityListVtableRva) return false;

    std::uintptr_t getEntityFunction = 0;
    const auto entityFunctionAddress = clientVtable + static_cast<std::uintptr_t>(config.entityGetEntityVtableSlot) * 4;
    if (!ReadPointer(state.handle, entityFunctionAddress, 4, getEntityFunction)) return false;
    if (getEntityFunction != state.clientBase + config.entityGetEntityFunctionRva) return false;

    std::uintptr_t engineVtable = 0;
    if (!ReadPointer(state.handle, state.engineBase + config.engineClientObjectRva, 4, engineVtable)) return false;
    if (engineVtable != state.engineBase + config.engineClientVtableRva) return false;

    std::uintptr_t matrixFunction = 0;
    const auto matrixFunctionAddress = engineVtable + static_cast<std::uintptr_t>(config.worldToScreenVtableSlot) * 4;
    if (!ReadPointer(state.handle, matrixFunctionAddress, 4, matrixFunction)) return false;
    if (matrixFunction != state.engineBase + config.worldToScreenFunctionRva) return false;

    std::int32_t highestIndex = -1;
    if (!ReadValue(state.handle, state.clientBase + config.highestEntityIndexRva, highestIndex)) return false;
    return highestIndex >= -1 && highestIndex <= static_cast<std::int32_t>(config.maxEntityIndex);
}

bool ReadWorldToScreenMatrix(const ProcessState& state, const Config& config, float matrix[16]) {
    std::uintptr_t viewRoot = 0;
    if (!ReadPointer(state.handle, state.engineBase + config.viewRootGlobalRva, 4, viewRoot) || viewRoot == 0) return false;

    std::uintptr_t viewVtable = 0;
    if (!ReadPointer(state.handle, viewRoot, 4, viewVtable) || viewVtable == 0) return false;

    std::uintptr_t expectedMethod = 0;
    if (!ReadPointer(state.handle, viewVtable + config.viewRootVtableCheckOffset, 4, expectedMethod)) return false;
    if (expectedMethod != state.engineBase + config.viewRootExpectedMethodRva) return false;

    std::int32_t viewCount = 0;
    if (!ReadValue(state.handle, viewRoot + config.viewCountOffset, viewCount)) return false;
    if (viewCount > 64) return false;

    std::uintptr_t matrixAddress = 0;
    if (viewCount <= 1) {
        matrixAddress = viewRoot + config.viewSingleMatrixOffset;
    } else {
        std::uintptr_t viewArray = 0;
        if (!ReadPointer(state.handle, viewRoot + config.viewArrayPointerOffset, 4, viewArray) || viewArray == 0) return false;
        const std::uint64_t displacement = static_cast<std::uint64_t>(viewCount) * config.viewRecordStride;
        const auto signedAddress = static_cast<std::int64_t>(viewArray) + static_cast<std::int64_t>(displacement) + config.viewMatrixArrayAdjustment;
        if (signedAddress <= 0) return false;
        matrixAddress = static_cast<std::uintptr_t>(signedAddress);
    }

    SIZE_T bytesRead = 0;
    if (!ReadProcessMemory(state.handle, reinterpret_cast<LPCVOID>(matrixAddress), matrix, sizeof(float) * 16, &bytesRead) || bytesRead != sizeof(float) * 16) return false;

    bool hasMagnitude = false;
    for (int index = 0; index < 16; ++index) {
        if (!std::isfinite(matrix[index])) return false;
        if (std::abs(matrix[index]) > 0.0001f) hasMagnitude = true;
    }
    return hasMagnitude;
}

bool IsNpcVtable(std::uintptr_t vtable, const ProcessState& state, const Config& config) {
    if (vtable < state.clientBase) return false;
    const auto rva = static_cast<std::uint64_t>(vtable - state.clientBase);
    return std::find(config.npcVtableRvas.begin(), config.npcVtableRvas.end(), rva) != config.npcVtableRvas.end();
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
    return result.x >= -100 && result.x <= width + 100 && result.y >= -100 && result.y <= height + 100;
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

    state.layoutValidated = ValidateLayout(state, config);
    return true;
}

void CloseProcess(ProcessState& state) {
    if (state.handle) CloseHandle(state.handle);
    state = {};
}

std::vector<EntityMarker> ReadNpcMarkers(const ProcessState& state, const Config& config, int width, int height) {
    std::vector<EntityMarker> markers;
    if (!state.handle || !state.layoutValidated || width <= 0 || height <= 0) return markers;

    float matrix[16]{};
    if (!ReadWorldToScreenMatrix(state, config, matrix)) return markers;

    std::int32_t highestIndex = -1;
    if (!ReadValue(state.handle, state.clientBase + config.highestEntityIndexRva, highestIndex)) return markers;
    if (highestIndex < 0) return markers;
    highestIndex = std::min(highestIndex, static_cast<std::int32_t>(config.maxEntityIndex));

    const std::size_t entryCount = static_cast<std::size_t>(highestIndex) + 1;
    const std::size_t bufferSize = entryCount * static_cast<std::size_t>(config.entityStride);
    std::vector<unsigned char> entityEntries(bufferSize);
    SIZE_T bytesRead = 0;
    if (!ReadProcessMemory(state.handle, reinterpret_cast<LPCVOID>(state.clientBase + config.entityArrayRva), entityEntries.data(), bufferSize, &bytesRead) || bytesRead != bufferSize) return markers;

    for (std::size_t index = 0; index < entryCount; ++index) {
        std::uint32_t entity32 = 0;
        const auto entryOffset = index * static_cast<std::size_t>(config.entityStride) + config.entityPointerOffset;
        if (entryOffset + sizeof(entity32) > entityEntries.size()) continue;
        std::memcpy(&entity32, entityEntries.data() + entryOffset, sizeof(entity32));
        const std::uintptr_t entity = entity32;
        if (entity < 0x10000) continue;

        std::uintptr_t vtable = 0;
        if (!ReadPointer(state.handle, entity, 4, vtable) || !IsNpcVtable(vtable, state, config)) continue;

        Vec3 origin{};
        if (!ReadValue(state.handle, entity + config.originOffset, origin)) continue;
        if (!std::isfinite(origin.x) || !std::isfinite(origin.y) || !std::isfinite(origin.z)) continue;

        POINT feet{};
        POINT head{};
        const Vec3 headPosition{origin.x, origin.y, origin.z + config.npcHeight};
        if (!WorldToScreen(origin, matrix, width, height, feet) || !WorldToScreen(headPosition, matrix, width, height, head)) continue;

        const int boxHeight = std::clamp(static_cast<int>(std::abs(feet.y - head.y)), 12, 240);
        const int boxWidth = std::clamp(static_cast<int>(boxHeight * 0.42f), 10, 120);
        const int centerX = (feet.x + head.x) / 2;
        const RECT bounds{
            centerX - boxWidth / 2,
            std::min(feet.y, head.y),
            centerX + boxWidth / 2,
            std::max(feet.y, head.y)
        };
        if (bounds.right < 0 || bounds.left > width || bounds.bottom < 0 || bounds.top > height) continue;
        markers.push_back({bounds, L"NPC"});
    }

    return markers;
}
