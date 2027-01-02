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
    bool use2D = false;
    bool showLabel = true;
};

struct NetvarOffsets {
    std::uint64_t health = 0;
    std::uint64_t maxHealth = 0;
    std::uint64_t armor = 0;
    std::uint64_t lifeState = 0;
    std::uint64_t team = 0;
    std::uint64_t activeWeapon = 0;
    std::uint64_t flags = 0;
    std::uint64_t viewOffsetZ = 0;
};

struct CachedNpc {
    std::uintptr_t identity = 0;
    std::uint64_t vtableRva = 0;
    std::string className;
    std::wstring name;
    std::wstring weapon;
    NetvarOffsets netvars;
    std::int32_t team = -1;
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
    std::int32_t maxHealth = 0;
    std::int32_t armor = 0;
    std::int32_t team = 0;
    bool hasHealth = false;
    bool hasMaxHealth = false;
    bool hasArmor = false;
    bool friendly = false;
    std::uint64_t healthOffset = 0;
};

struct ScanStats {
    std::int32_t highestIndex = -1;
    std::int32_t slotsRead = 0;
    std::int32_t nonNullPointers = 0;
    std::int32_t moduleVtables = 0;
    std::int32_t classMatches = 0;
    std::int32_t teamMatches = 0;
    std::int32_t lifeStatePassed = 0;
    std::int32_t bboxPassed = 0;
    std::int32_t boundsReused = 0;
    std::int32_t boundsRejected = 0;
    std::int32_t hostileMatches = 0;
    std::int32_t friendlyMatches = 0;
    std::int32_t validEntities = 0;
    std::int32_t projectedEntities = 0;
    std::int32_t clientClasses = 0;
    std::int32_t netvarHealth = 0;
    std::int32_t netvarArmor = 0;
    std::uint64_t playerFlagsOffset = 0;
    std::uint64_t playerViewOffsetZOffset = 0;
    std::int32_t healthSample = 0;
    std::int32_t healthReadCount = 0;
    std::uint64_t healthOffset = 0;
    double matrixTicksPerSecond = 0.0;
    double markerTicksPerSecond = 0.0;
    double matrixAgeMs = 0.0;
    double drawAgeMs = 0.0;
    double frameTimeMs = 0.0;
    double maxTickMs = 0.0;
    double scanDurationMs = 0.0;
    double scanEntityListMs = 0.0;
    double scanMetadataMs = 0.0;
    double scanClassificationMs = 0.0;
    double matrixDurationMs = 0.0;
    double npcReadDurationMs = 0.0;
    double windowUpdateMs = 0.0;
    std::uint64_t skippedFrames = 0;
    std::int32_t spikeOperation = 0;
    bool healthSampleSet = false;
    bool healthHasValue = false;
    bool indexRead = false;
    bool entityListRead = false;
    bool matrixValid = false;
    bool scanComplete = false;
};

struct MatrixDiagnostics {
    std::uintptr_t matrixAddress = 0;
    std::int32_t failureStage = 0;
    bool valid = false;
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
bool AttachCurrentProcess(ProcessState& state, const Config& config);
void CloseProcess(ProcessState& state);
bool ReadWorldToScreenMatrix(const ProcessState& state, const Config& config, float matrix[16], MatrixDiagnostics* diagnostics = nullptr);
std::vector<CachedNpc> ScanNpcEntities(const ProcessState& state, const Config& config, bool showFriendly, ScanStats& stats);
std::vector<WorldNpc> ReadCachedNpcSnapshots(const ProcessState& state, const Config& config, const std::vector<CachedNpc>& cached, ScanStats& stats);
std::vector<EntityMarker> ProjectNpcMarkers(const std::vector<WorldNpc>& entities, const float matrix[16], int width, int height, float maxDistance);
