#pragma once

#include <windows.h>
#include <cstdint>
#include <cstddef>
#include <limits>
#include <cwchar>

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
    std::uint32_t hookedPresent = 0;
    std::uint32_t hookedEndScene = 0;
    std::uint32_t hookedPresentEx = 0;
    std::uint32_t deviceVtable = 0;
    std::uint32_t markersDrawn = 0;
    std::uint32_t playerFlagsOffset = 0;
    std::uint32_t playerViewOffsetZOffset = 0;
    std::uint32_t localPlayerIndex = 0;
    std::uint32_t localPlayer = 0;
    std::uint32_t entityList = 0;
    std::uint32_t aimTarget = 0;
    std::uint32_t aimFov = 0;
};

constexpr std::uint32_t kDiagnosticsMagic = 0x33444F53;
constexpr std::uint32_t kDiagnosticsVersion = 4;
constexpr std::uint32_t kDiagnosticsSlotCount = 3;

struct alignas(8) InternalDiagnosticsHeader {
    std::uint32_t magic = 0;
    std::uint32_t version = 0;
    std::uint32_t totalSize = 0;
    std::uint32_t slotCount = 0;
    std::uint32_t slotStride = 0;
    volatile LONG sequence = 0;
    volatile LONG activeSlot = 0;
};

struct InternalDiagnosticsMapping {
    InternalDiagnosticsHeader header{};
    InternalDiagnostics slots[kDiagnosticsSlotCount]{};
};

constexpr std::size_t kDiagnosticsRequiredSize =
    sizeof(InternalDiagnosticsHeader) + kDiagnosticsSlotCount * sizeof(InternalDiagnostics);

inline bool IsMappedRangeValid(const void* base, std::size_t mappedSize, const volatile void* address, std::size_t length) {
    if (!base || !address || mappedSize == 0 || length == 0) return false;
    const auto baseAddress = reinterpret_cast<std::uintptr_t>(base);
    const auto targetAddress = reinterpret_cast<std::uintptr_t>(address);
    const auto maximum = std::numeric_limits<std::uintptr_t>::max();
    if (mappedSize > maximum - baseAddress || length > maximum - targetAddress) return false;
    const auto mappedEnd = baseAddress + mappedSize;
    const auto targetEnd = targetAddress + length;
    return targetAddress >= baseAddress && targetEnd <= mappedEnd;
}

static_assert(offsetof(InternalDiagnosticsMapping, slots) == sizeof(InternalDiagnosticsHeader));
static_assert(sizeof(InternalDiagnosticsMapping) == kDiagnosticsRequiredSize);

inline bool IsInternalDiagnosticsLayoutValid(const void* base, std::size_t mappedSize) {
    if (mappedSize < kDiagnosticsRequiredSize ||
        !IsMappedRangeValid(base, mappedSize, base, sizeof(InternalDiagnosticsHeader))) return false;
    const auto address = reinterpret_cast<std::uintptr_t>(base);
    if (mappedSize > std::numeric_limits<std::uintptr_t>::max() - address) return false;
    const auto* header = static_cast<const InternalDiagnosticsHeader*>(base);
    if (header->magic != kDiagnosticsMagic || header->version != kDiagnosticsVersion ||
        header->totalSize < kDiagnosticsRequiredSize || header->totalSize > mappedSize ||
        header->slotCount != kDiagnosticsSlotCount || header->slotStride != sizeof(InternalDiagnostics)) return false;
    return true;
}

inline InternalDiagnostics* GetInternalDiagnosticsSlot(void* base, std::size_t mappedSize, std::uint32_t index) {
    if (!IsInternalDiagnosticsLayoutValid(base, mappedSize)) return nullptr;
    auto* header = static_cast<InternalDiagnosticsHeader*>(base);
    if (index >= header->slotCount || header->slotStride < sizeof(InternalDiagnostics)) return nullptr;
    if (index > (std::numeric_limits<std::size_t>::max() - sizeof(InternalDiagnosticsHeader)) / header->slotStride)
        return nullptr;
    const std::size_t offset = sizeof(InternalDiagnosticsHeader) +
        static_cast<std::size_t>(index) * header->slotStride;
    if (offset > mappedSize || sizeof(InternalDiagnostics) > mappedSize - offset) return nullptr;
    const auto begin = reinterpret_cast<std::uintptr_t>(base);
    if (offset > std::numeric_limits<std::uintptr_t>::max() - begin) return nullptr;
    const auto slotAddress = begin + offset;
    auto* slot = reinterpret_cast<InternalDiagnostics*>(slotAddress);
    if (!IsMappedRangeValid(base, mappedSize, slot, sizeof(InternalDiagnostics))) return nullptr;
    return slot;
}

inline void BuildInternalDiagnosticsMappingName(DWORD processId, wchar_t* output, size_t capacity) {
    if (!output || capacity == 0) return;
    swprintf_s(output, capacity, L"Local\\SynergyOverlay036.Diagnostics.%lu", processId);
}

struct InternalSharedSettings {
    volatile LONG maxDistance = 5000;
    volatile LONG showFriendly = 0;
    volatile LONG boxStyle = 1;
    volatile LONG internalVisible = 1;
    volatile LONG hotkey = VK_F8;
    volatile LONG autoBhop = 0;
    volatile LONG aimbotEnabled = 0;
    volatile LONG aimFov = 12;
    volatile LONG showFovCircle = 0;
    volatile LONG aimTarget = 0;
    volatile LONG aimOnFire = 1;
};

constexpr wchar_t kInternalSettingsMappingName[] = L"Local\\SynergyOverlay036.Settings";
