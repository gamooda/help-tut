#include "process.hpp"

#include <TlHelp32.h>
#include <algorithm>
#include <cmath>
#include <optional>
#include <string_view>
#include <vector>
#include <sstream>
#include <limits>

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

std::vector<int> ParsePattern(const std::string& pattern) {
    std::vector<int> bytes;
    std::istringstream stream(pattern);
    std::string token;
    while (stream >> token) {
        if (token == "?" || token == "??") {
            bytes.push_back(-1);
            continue;
        }
        try {
            bytes.push_back(std::stoi(token, nullptr, 16) & 0xFF);
        } catch (...) {
            return {};
        }
    }
    return bytes;
}

std::optional<std::uintptr_t> ScanPattern(const ProcessState& state, const std::string& pattern, std::int64_t adjustment) {
    const auto bytes = ParsePattern(pattern);
    if (bytes.empty() || state.moduleSize == 0 || state.moduleSize > 128u * 1024u * 1024u) return std::nullopt;
    std::vector<unsigned char> image(state.moduleSize);
    SIZE_T read = 0;
    if (!ReadProcessMemory(state.handle, reinterpret_cast<LPCVOID>(state.moduleBase), image.data(), image.size(), &read) || read != image.size()) return std::nullopt;
    if (bytes.size() > image.size()) return std::nullopt;
    for (std::size_t i = 0; i <= image.size() - bytes.size(); ++i) {
        bool match = true;
        for (std::size_t j = 0; j < bytes.size(); ++j) {
            if (bytes[j] >= 0 && image[i + j] != static_cast<unsigned char>(bytes[j])) {
                match = false;
                break;
            }
        }
        if (match) {
            const auto candidate = static_cast<std::int64_t>(i) + adjustment;
            if (candidate < 0 || candidate >= state.moduleSize) return std::nullopt;
            return static_cast<std::uintptr_t>(candidate);
        }
    }
    return std::nullopt;
}

std::uintptr_t ResolveOffset(const ProcessState& state, const Config& config, bool entityList) {
    const auto configured = entityList ? config.entityListOffset : config.viewMatrixOffset;
    if (!config.patternScanEnabled) return static_cast<std::uintptr_t>(configured);
    const auto& pattern = entityList ? config.entityListPattern : config.viewMatrixPattern;
    const auto adjustment = entityList ? config.entityListPatternAdjustment : config.viewMatrixPatternAdjustment;
    if (pattern.empty()) return static_cast<std::uintptr_t>(configured);
    const auto found = ScanPattern(state, pattern, adjustment);
    return found.value_or(static_cast<std::uintptr_t>(configured));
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

DWORD FindSynergyProcess(const std::wstring& moduleName) {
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
        HANDLE process = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, processId);
        if (!process) continue;

        std::uintptr_t moduleBase = 0;
        std::uint32_t moduleSize = 0;
        const bool hasClientModule = FindModule(processId, moduleName, moduleBase, moduleSize);
        CloseHandle(process);

        if (hasClientModule && FindWindowForProcess(processId)) return processId;
    }

    return 0;
}

bool AttachProcess(ProcessState& state, const Config& config) {
    CloseProcess(state);
    const DWORD processId = FindSynergyProcess(config.moduleName);
    if (processId == 0) return false;

    HANDLE process = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, FALSE, processId);
    if (!process) return false;

    state.handle = process;
    state.processId = processId;
    state.gameWindow = FindWindowForProcess(processId);

    if (!FindModule(processId, config.moduleName, state.moduleBase, state.moduleSize)) {
        CloseProcess(state);
        return false;
    }

    BOOL isWow64 = FALSE;
    if (IsWow64Process(process, &isWow64)) {
        state.targetPointerSize = isWow64 ? 4u : 8u;
    }

    if (state.targetPointerSize == 0) {
        CloseProcess(state);
        return false;
    }

    if (OffsetsConfigured(config)) {
        state.resolvedEntityListOffset = ResolveOffset(state, config, true);
        state.resolvedViewMatrixOffset = ResolveOffset(state, config, false);
        state.offsetsResolved = state.resolvedEntityListOffset != 0 && state.resolvedViewMatrixOffset != 0;
    }

    return true;
}

void CloseProcess(ProcessState& state) {
    if (state.handle) CloseHandle(state.handle);
    state = {};
}

std::vector<EntityMarker> ReadNpcMarkers(const ProcessState& state, const Config& config, int width, int height) {
    std::vector<EntityMarker> markers;
    if (!state.handle || state.moduleBase == 0 || !OffsetsConfigured(config) || !state.offsetsResolved || width <= 0 || height <= 0) return markers;

    const auto entityListOffset = state.resolvedEntityListOffset;
    const auto viewMatrixOffset = state.resolvedViewMatrixOffset;

    std::uintptr_t entityList = 0;
    if (!ReadPointer(state.handle, state.moduleBase + entityListOffset, state.targetPointerSize, entityList) || entityList == 0) return markers;

    float matrix[16]{};
    SIZE_T matrixRead = 0;
    if (!ReadProcessMemory(state.handle, reinterpret_cast<LPCVOID>(state.moduleBase + viewMatrixOffset), matrix, sizeof(matrix), &matrixRead) || matrixRead != sizeof(matrix)) return markers;

    for (std::uint32_t index = 0; index < config.maxEntities; ++index) {
        const auto entryAddress = entityList + static_cast<std::uintptr_t>(index) * config.entityStride + config.entityPointerOffset;
        std::uintptr_t entity = 0;
        if (!ReadPointer(state.handle, entryAddress, state.targetPointerSize, entity) || entity == 0) continue;

        std::uint32_t flags = 0;
        if (!ReadValue(state.handle, entity + config.npcFlagOffset, flags)) continue;
        if ((flags & static_cast<std::uint32_t>(config.npcFlagMask)) != static_cast<std::uint32_t>(config.npcFlagMask)) continue;

        Vec3 origin{};
        if (!ReadValue(state.handle, entity + config.originOffset, origin)) continue;
        if (!std::isfinite(origin.x) || !std::isfinite(origin.y) || !std::isfinite(origin.z)) continue;

        POINT feet{};
        POINT head{};
        Vec3 headPosition{origin.x, origin.y, origin.z + config.npcHeight};
        if (!WorldToScreen(origin, matrix, width, height, feet) || !WorldToScreen(headPosition, matrix, width, height, head)) continue;

        const int boxHeight = std::clamp(static_cast<int>(std::abs(feet.y - head.y)), 12, 240);
        const int boxWidth = std::clamp(static_cast<int>(boxHeight * 0.42f), 10, 120);
        const int centerX = (feet.x + head.x) / 2;
        RECT bounds{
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
