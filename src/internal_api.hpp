#pragma once

#include <windows.h>
#include <cstdint>

struct InternalDiagnostics {
    std::uint32_t presentCalls = 0;
    std::uint32_t endSceneCalls = 0;
    std::uint32_t deviceCreated = 0;
    std::uint32_t d3d9exDetected = 0;
    std::uint32_t resetCalls = 0;
    std::uint32_t hookInstalled = 0;
    std::uint32_t matrixValid = 0;
    std::uint32_t entityCount = 0;
    std::uint32_t matrixFailureStage = 0;
    std::uint32_t lastError = 0;
    std::uint32_t clientBase = 0;
    std::uint32_t engineBase = 0;
    std::uint32_t matrixAddress = 0;
    std::uint32_t matrixRva = 0;
    std::uint32_t scanComplete = 0;
    std::uint32_t deviceLost = 0;
    std::uint32_t engineViewRootRva = 0;
    std::uint32_t viewRootCheckOffset = 0;
    std::uint32_t viewRootExpectedMethodRva = 0;
    std::uint32_t viewCountOffset = 0;
    std::uint32_t viewArrayPointerOffset = 0;
    std::uint32_t viewSingleMatrixOffset = 0;
};

struct InternalSharedSettings {
    volatile LONG maxDistance = 5000;
    volatile LONG showFriendly = 0;
    volatile LONG boxStyle = 1;
    volatile LONG internalVisible = 1;
    volatile LONG hotkey = VK_F8;
};

constexpr wchar_t kInternalSettingsMappingName[] = L"Local\\SynergyOverlay031.Settings";
