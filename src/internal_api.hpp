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
};

constexpr std::uint32_t kDiagnosticsMagic = 0x33444F53;
constexpr std::uint32_t kDiagnosticsVersion = 2;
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

static_assert(offsetof(InternalDiagnosticsMapping, slots) == sizeof(InternalDiagnosticsHeader));
static_assert(sizeof(InternalDiagnosticsMapping) == kDiagnosticsRequiredSize);

inline bool IsInternalDiagnosticsLayoutValid(const void* base, std::size_t mappedSize) {
    if (!base || mappedSize < kDiagnosticsRequiredSize) return false;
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
    const auto end = begin + mappedSize;
    const auto slotAddress = begin + offset;
    if (slotAddress < begin || slotAddress > end - sizeof(InternalDiagnostics)) return nullptr;
    return reinterpret_cast<InternalDiagnostics*>(slotAddress);
}

inline void BuildInternalDiagnosticsMappingName(DWORD processId, wchar_t* output, size_t capacity) {
    if (!output || capacity == 0) return;
    swprintf_s(output, capacity, L"Local\\SynergyOverlay034.Diagnostics.%lu", processId);
}

struct InternalSharedSettings {
    volatile LONG maxDistance = 5000;
    volatile LONG showFriendly = 0;
    volatile LONG boxStyle = 1;
    volatile LONG internalVisible = 1;
    volatile LONG hotkey = VK_F8;
};

constexpr wchar_t kInternalSettingsMappingName[] = L"Local\\SynergyOverlay034.Settings";
