#pragma once

#include "config.hpp"

#include <windows.h>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

struct EntityMarker {
    std::uintptr_t identity = 0;
    RECT bounds{};
    std::array<POINT, 24> edges{};
    std::uint8_t edgeCount = 0;
    std::wstring name;
    std::wstring details;
    bool friendly = false;
};

struct WorldNpc {
    std::uintptr_t identity = 0;
    std::array<float, 3> origin{};
    std::array<float, 3> mins{};
    std::array<float, 3> maxs{};
    std::wstring name;
    std::wstring weapon;
    std::int32_t health = 0;
    std::int32_t team = 0;
    bool hasHealth = false;
    bool friendly = false;
};

struct ScanStats {
    std::int32_t highestIndex = -1;
    std::int32_t slotsRead = 0;
    std::int32_t nonNullPointers = 0;
    std::int32_t moduleVtables = 0;
    std::int32_t hostileMatches = 0;
    std::int32_t friendlyMatches = 0;
    std::int32_t validEntities = 0;
    std::int32_t projectedEntities = 0;
    bool indexRead = false;
    bool entityListRead = false;
    bool matrixValid = false;
};

struct ProcessState {
    HANDLE handle = nullptr;
    DWORD processId = 0;
    std::uintptr_t clientBase = 0;
    std::uint32_t clientSize = 0;
    std::uintptr_t engineBase = 0;
    std::uint32_t engineSize = 0;
    HWND gameWindow = nullptr;
    std::uint32_t targetPointerSize = 0;
    bool layoutValidated = false;
};

HWND FindSynergyWindow(DWORD processId);
DWORD FindSynergyProcess(const Config& config);
bool AttachProcess(ProcessState& state, const Config& config);
void CloseProcess(ProcessState& state);
bool ReadWorldToScreenMatrix(const ProcessState& state, const Config& config, float matrix[16]);
std::vector<WorldNpc> ReadNpcEntities(const ProcessState& state, const Config& config, bool showFriendly, ScanStats& stats);
std::vector<EntityMarker> ProjectNpcMarkers(const std::vector<WorldNpc>& entities, const float matrix[16], int width, int height);
