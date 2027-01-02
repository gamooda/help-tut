#include "config.hpp"
#include "process.hpp"
#include "overlay.hpp"
#include "internal_api.hpp"
#include "logging.hpp"

#include <windows.h>
#include <d3d9.h>
#include <TlHelp32.h>
#include <filesystem>
#include <string>
#include <vector>
#include <array>
#include <atomic>
#include <memory>
#include <thread>
#include <mutex>
#include <chrono>
#include <cstring>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <cmath>

namespace {
using Create9Function = IDirect3D9* (WINAPI*)(UINT);
using Create9ExFunction = HRESULT (WINAPI*)(UINT, IDirect3D9Ex**);
using CreateDeviceFunction = HRESULT (STDMETHODCALLTYPE*)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
using CreateDeviceExFunction = HRESULT (STDMETHODCALLTYPE*)(IDirect3D9Ex*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, D3DDISPLAYMODEEX*, IDirect3DDevice9Ex**);
using PresentFunction = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
using PresentExFunction = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice9Ex*, const RECT*, const RECT*, HWND, const RGNDATA*, DWORD);
using EndSceneFunction = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice9*);
using ResetFunction = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
using ResetExFunction = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice9Ex*, D3DPRESENT_PARAMETERS*, D3DDISPLAYMODEEX*);

struct InternalFrame {
    std::vector<EntityMarker> markers;
    BoxStyle style = BoxStyle::ThreeD;
    bool showFovCircle = false;
    float fovRadius = 0.0f;
    int width = 0;
    int height = 0;
};

struct Vertex {
    float x;
    float y;
    float z;
    float rhw;
    D3DCOLOR color;
};

struct ImportPatch {
    void** slot = nullptr;
    void* original = nullptr;
    void* replacement = nullptr;
};

HINSTANCE g_module = nullptr;
HMODULE g_d3d9Module = nullptr;
std::atomic_bool g_stop{false};
std::atomic_bool g_startRequested{false};
std::atomic_bool g_crashFilterInstalled{false};
LPTOP_LEVEL_EXCEPTION_FILTER g_previousExceptionFilter = nullptr;
std::atomic_bool g_visible{true};
std::atomic_bool g_ready{false};
std::atomic_bool g_hookInstalled{false};
std::atomic_bool g_deviceLost{false};
std::atomic_bool g_endSceneObserved{false};
std::atomic_bool g_frameRendered{false};
std::atomic_ulong g_activeHooks{0};
std::atomic_ulong g_activeFactoryHooks{0};
std::atomic_ulong g_presentCalls{0};
std::atomic_ulong g_endSceneCalls{0};
std::atomic_ulong g_deviceCreated{0};
std::atomic_bool g_hookedPresent{false};
std::atomic_bool g_hookedEndScene{false};
std::atomic_bool g_hookedPresentEx{false};
std::atomic<std::uintptr_t> g_deviceVtable{0};
std::atomic_ulong g_markersDrawn{0};
std::atomic<std::uintptr_t> g_playerFlagsOffset{0};
std::atomic<std::uintptr_t> g_playerViewOffsetZOffset{0};
std::atomic<std::uintptr_t> g_localPlayer{0};
std::atomic_ulong g_localPlayerIndex{0};
std::atomic<std::uintptr_t> g_engineClient{0};
std::atomic<std::uintptr_t> g_clientEntityList{0};
const char* g_engineInterfaceName = "unresolved";
const char* g_entityListInterfaceName = "unresolved";
std::atomic<std::uintptr_t> g_aimTarget{0};
std::atomic<float> g_aimTargetFov{0.0f};
std::atomic_bool g_gameInterfacesReady{false};
std::atomic_ulong g_deviceProbeAttempts{0};
std::vector<Create9Function> g_create9Routes;
std::vector<Create9ExFunction> g_create9ExRoutes;
std::unordered_set<std::uintptr_t> g_probedFactoryVtables;
std::atomic_ulong g_createDeviceCalls{0};
std::atomic_ulong g_createDeviceExCalls{0};
std::atomic<std::uintptr_t> g_lastFactoryObject{0};
std::atomic<std::uintptr_t> g_lastFactoryVtable{0};
std::atomic<std::uintptr_t> g_lastExFactoryObject{0};
std::atomic<std::uintptr_t> g_lastExFactoryVtable{0};
std::atomic_ulong g_d3d9ExDetected{0};
std::atomic_ulong g_create9IatHooks{0};
std::atomic_ulong g_create9ExIatHooks{0};
std::atomic_ulong g_resetCalls{0};
std::atomic_ulong g_entityCount{0};
std::atomic_ulong g_clientBaseDiagnostic{0};
std::atomic_ulong g_engineBaseDiagnostic{0};
std::atomic_ulong g_engineViewRootRva{0};
std::atomic_ulong g_viewRootCheckOffset{0};
std::atomic_ulong g_viewRootExpectedMethodRva{0};
std::atomic_ulong g_viewCountOffset{0};
std::atomic_ulong g_viewArrayPointerOffset{0};
std::atomic_ulong g_viewSingleMatrixOffset{0};
std::atomic_ulong g_lastError{0};
std::atomic_ulong g_matrixFailureStage{0};
std::atomic_ulong g_matrixAddress{0};
std::atomic_ulong g_matrixRva{0};
std::atomic_bool g_matrixValid{false};
std::atomic_bool g_scanComplete{false};
std::atomic_bool g_modulesInitialized{false};
std::atomic<std::shared_ptr<const InternalFrame>> g_frame;
std::atomic<std::shared_ptr<const std::vector<CachedNpc>>> g_cachedEntities;
std::thread g_worker;
std::wstring g_configPath;
SIZE_T g_sharedSettingsMappedSize = 0;
std::array<InternalDiagnostics*, kDiagnosticsSlotCount> g_diagnosticsSlots{};
ProcessState g_process;
InternalSharedSettings* g_sharedSettings = nullptr;
HANDLE g_sharedSettingsMapping = nullptr;
std::vector<ImportPatch> g_importPatches;
std::vector<ImportPatch> g_vtablePatches;
std::mutex g_patchMutex;
std::mutex g_deviceProbeMutex;
bool g_probeWindowClassRegistered = false;
bool g_bhopWasGrounded = false;
std::chrono::steady_clock::time_point g_nextLocalPlayerUpdate{};
std::chrono::steady_clock::time_point g_nextAimLog{};
Create9Function g_originalCreate9 = nullptr;
Create9ExFunction g_originalCreate9Ex = nullptr;
Create9Function g_exportCreate9 = nullptr;
Create9ExFunction g_exportCreate9Ex = nullptr;
CreateDeviceFunction g_originalCreateDevice = nullptr;
CreateDeviceExFunction g_originalCreateDeviceEx = nullptr;
PresentFunction g_originalPresent = nullptr;
PresentExFunction g_originalPresentEx = nullptr;
EndSceneFunction g_originalEndScene = nullptr;
ResetFunction g_originalReset = nullptr;
ResetExFunction g_originalResetEx = nullptr;
InternalDiagnostics g_diagnostics{};
InternalDiagnosticsHeader* g_diagnosticsBlock = nullptr;
SIZE_T g_diagnosticsMappedSize = 0;
HANDLE g_diagnosticsMapping = nullptr;
std::atomic<unsigned long> g_diagnosticsLoggedSlots{0};




bool AttachDiagnosticsMapping() {
    wchar_t name[128]{};
    BuildInternalDiagnosticsMappingName(GetCurrentProcessId(), name, _countof(name));
    HANDLE mapping = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, name);
    if (!mapping) {
        synergylog::Write(g_module, L"SynergyInternal.log",
            "Diagnostics OpenFileMapping failed name=%ls error=%lu",
            name, GetLastError());
        return false;
    }

    const SIZE_T requiredSize = kDiagnosticsRequiredSize;
    auto* header = static_cast<InternalDiagnosticsHeader*>(
        MapViewOfFile(mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, requiredSize));
    if (!header) {
        const DWORD error = GetLastError();
        CloseHandle(mapping);
        synergylog::Write(g_module, L"SynergyInternal.log",
            "Diagnostics MapViewOfFile failed name=%ls required_size=%llu error=%lu",
            name, static_cast<unsigned long long>(requiredSize), error);
        return false;
    }

    if (!IsInternalDiagnosticsLayoutValid(header, requiredSize)) {
        synergylog::Write(g_module, L"SynergyInternal.log",
            "Diagnostics mapping invalid name=%ls base=%p mapped_size=%llu magic=0x%08lX version=%lu total_size=%lu slot_count=%lu slot_stride=%lu required_size=%llu",
            name, header, static_cast<unsigned long long>(requiredSize), header->magic, header->version,
            header->totalSize, header->slotCount, header->slotStride,
            static_cast<unsigned long long>(kDiagnosticsRequiredSize));
        UnmapViewOfFile(header);
        CloseHandle(mapping);
        return false;
    }

    InternalDiagnostics* slot0 = GetInternalDiagnosticsSlot(header, requiredSize, 0);
    InternalDiagnostics* slot1 = GetInternalDiagnosticsSlot(header, requiredSize, 1);
    InternalDiagnostics* slot2 = GetInternalDiagnosticsSlot(header, requiredSize, 2);
    if (!slot0 || !slot1 || !slot2) {
        synergylog::Write(g_module, L"SynergyInternal.log",
            "Diagnostics mapping rejected: one or more cached slots are out of bounds base=%p mapped_size=%llu slot0=%p slot1=%p slot2=%p",
            header, static_cast<unsigned long long>(requiredSize), slot0, slot1, slot2);
        UnmapViewOfFile(header);
        CloseHandle(mapping);
        return false;
    }
    g_diagnosticsMapping = mapping;
    g_diagnosticsBlock = header;
    g_diagnosticsMappedSize = requiredSize;
    g_diagnosticsSlots = {slot0, slot1, slot2};
    synergylog::Write(g_module, L"SynergyInternal.log",
        "Diagnostics mapping attached name=%ls base=%p mapped_size=%llu slot_count=%lu slot_stride=%lu slot0=%p slot1=%p slot2=%p owner=DLL pid=%lu",
        name, header, static_cast<unsigned long long>(g_diagnosticsMappedSize),
        header->slotCount, header->slotStride, slot0, slot1, slot2, GetCurrentProcessId());
    return true;
}

void CloseDiagnosticsMapping() {
    if (g_diagnosticsBlock) {
        synergylog::Write(g_module, L"SynergyInternal.log",
            "Diagnostics mapping released owner=DLL base=%p mapped_size=%llu slot_count=%lu slot_stride=%lu",
            g_diagnosticsBlock, static_cast<unsigned long long>(g_diagnosticsMappedSize),
            g_diagnosticsBlock->slotCount, g_diagnosticsBlock->slotStride);
        UnmapViewOfFile(g_diagnosticsBlock);
        g_diagnosticsBlock = nullptr;
        g_diagnosticsMappedSize = 0;
    }
    g_diagnosticsSlots.fill(nullptr);
    if (g_diagnosticsMapping) {
        CloseHandle(g_diagnosticsMapping);
        g_diagnosticsMapping = nullptr;
    }
}

bool IsDiagnosticsWriteAllowed(const volatile void* address, SIZE_T size, std::uint32_t slotIndex, const char* operation) {
    const auto base = g_diagnosticsBlock;
    const SIZE_T mappedSize = g_diagnosticsMappedSize;
    if (IsMappedRangeValid(base, mappedSize, address, size)) return true;
    const auto baseAddress = reinterpret_cast<std::uintptr_t>(base);
    const auto targetAddress = reinterpret_cast<std::uintptr_t>(address);
    const auto rva = address && targetAddress >= baseAddress ? targetAddress - baseAddress :
        std::numeric_limits<std::uintptr_t>::max();
    void* logAddress = const_cast<void*>(address);
    synergylog::Write(g_module, L"SynergyInternal.log",
        "diagnostics write out of bounds operation=%s base=%p mapped_size=%llu slot_index=%lu ptr=%p size=%llu RVA=0x%llX",
        operation ? operation : "unknown", base, static_cast<unsigned long long>(mappedSize),
        static_cast<unsigned long>(slotIndex), logAddress, static_cast<unsigned long long>(size),
        static_cast<unsigned long long>(rva));
    return false;
}

bool WriteDiagnosticsLong(volatile LONG* address, LONG value, std::uint32_t slotIndex, const char* operation) {
    if (!IsDiagnosticsWriteAllowed(address, sizeof(LONG), slotIndex, operation)) return false;
    InterlockedExchange(address, value);
    return true;
}

bool IsSharedSettingsFieldValid(volatile LONG* address, const char* fieldName) {
    if (!IsMappedRangeValid(g_sharedSettings, g_sharedSettingsMappedSize, address, sizeof(LONG)) ||
        (reinterpret_cast<std::uintptr_t>(address) % alignof(LONG)) != 0) {
        synergylog::Write(g_module, L"SynergyInternal.log",
            "shared settings field out of bounds field=%s base=%p mapped_size=%llu ptr=%p size=%llu",
            fieldName ? fieldName : "unknown", g_sharedSettings,
            static_cast<unsigned long long>(g_sharedSettingsMappedSize), address,
            static_cast<unsigned long long>(sizeof(LONG)));
        return false;
    }
    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQuery(const_cast<const LONG*>(address), &info, sizeof(info)) || info.State != MEM_COMMIT ||
        (info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0) {
        synergylog::Write(g_module, L"SynergyInternal.log",
            "shared settings field not committed field=%s base=%p mapped_size=%llu ptr=%p protect=0x%08lX",
            fieldName ? fieldName : "unknown", g_sharedSettings,
            static_cast<unsigned long long>(g_sharedSettingsMappedSize), address, info.Protect);
        return false;
    }
    const DWORD protection = info.Protect & 0xFF;
    const bool writable = protection == PAGE_READWRITE || protection == PAGE_WRITECOPY ||
        protection == PAGE_EXECUTE_READWRITE || protection == PAGE_EXECUTE_WRITECOPY;
    if (!writable) {
        synergylog::Write(g_module, L"SynergyInternal.log",
            "shared settings field is not writable field=%s base=%p mapped_size=%llu ptr=%p protect=0x%08lX",
            fieldName ? fieldName : "unknown", g_sharedSettings,
            static_cast<unsigned long long>(g_sharedSettingsMappedSize), address, info.Protect);
        return false;
    }
    return true;
}

LONG ReadSharedSetting(volatile LONG* address, LONG fallback, const char* fieldName) {
    if (!IsSharedSettingsFieldValid(address, fieldName)) return fallback;
    return InterlockedCompareExchange(address, 0, 0);
}

bool AttachSharedSettingsMapping() {
    HANDLE mapping = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, kInternalSettingsMappingName);
    if (!mapping) {
        synergylog::Write(g_module, L"SynergyInternal.log",
            "Shared settings OpenFileMapping failed name=%ls error=%lu",
            kInternalSettingsMappingName, GetLastError());
        return false;
    }
    auto* settings = static_cast<InternalSharedSettings*>(
        MapViewOfFile(mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(InternalSharedSettings)));
    if (!settings) {
        const DWORD error = GetLastError();
        CloseHandle(mapping);
        synergylog::Write(g_module, L"SynergyInternal.log",
            "Shared settings MapViewOfFile failed name=%ls access=READ|WRITE required_size=%llu error=%lu",
            kInternalSettingsMappingName, static_cast<unsigned long long>(sizeof(InternalSharedSettings)), error);
        return false;
    }
    g_sharedSettingsMapping = mapping;
    g_sharedSettings = settings;
    g_sharedSettingsMappedSize = sizeof(InternalSharedSettings);
    const bool valid =
        IsSharedSettingsFieldValid(&settings->maxDistance, "maxDistance") &&
        IsSharedSettingsFieldValid(&settings->showFriendly, "showFriendly") &&
        IsSharedSettingsFieldValid(&settings->boxStyle, "boxStyle") &&
        IsSharedSettingsFieldValid(&settings->internalVisible, "internalVisible") &&
        IsSharedSettingsFieldValid(&settings->hotkey, "hotkey");
    if (!valid) {
        UnmapViewOfFile(g_sharedSettings);
        g_sharedSettings = nullptr;
        g_sharedSettingsMappedSize = 0;
        CloseHandle(g_sharedSettingsMapping);
        g_sharedSettingsMapping = nullptr;
        return false;
    }
    synergylog::Write(g_module, L"SynergyInternal.log",
        "Shared settings attached name=%ls base=%p mapped_size=%llu access=READ|WRITE fields=%p,%p,%p,%p,%p",
        kInternalSettingsMappingName, g_sharedSettings,
        static_cast<unsigned long long>(g_sharedSettingsMappedSize),
        &settings->maxDistance, &settings->showFriendly, &settings->boxStyle,
        &settings->internalVisible, &settings->hotkey);
    return true;
}

void CloseSharedSettingsMapping() {
    if (g_sharedSettings) {
        UnmapViewOfFile(g_sharedSettings);
        g_sharedSettings = nullptr;
    }
    g_sharedSettingsMappedSize = 0;
    if (g_sharedSettingsMapping) {
        CloseHandle(g_sharedSettingsMapping);
        g_sharedSettingsMapping = nullptr;
    }
}

InternalDiagnostics BuildDiagnosticsSnapshot() {
    InternalDiagnostics diagnostics{};
    diagnostics.presentCalls = static_cast<std::uint32_t>(g_presentCalls.load(std::memory_order_acquire));
    diagnostics.endSceneCalls = static_cast<std::uint32_t>(g_endSceneCalls.load(std::memory_order_acquire));
    diagnostics.deviceCreated = static_cast<std::uint32_t>(g_deviceCreated.load(std::memory_order_acquire));
    diagnostics.d3d9exDetected = static_cast<std::uint32_t>(g_d3d9ExDetected.load(std::memory_order_acquire));
    diagnostics.resetCalls = static_cast<std::uint32_t>(g_resetCalls.load(std::memory_order_acquire));
    diagnostics.hookInstalled = g_hookInstalled.load(std::memory_order_acquire) ? 1 : 0;
    diagnostics.matrixValid = g_matrixValid.load(std::memory_order_acquire) ? 1 : 0;
    diagnostics.entityCount = static_cast<std::uint32_t>(g_entityCount.load(std::memory_order_acquire));
    diagnostics.matrixFailureStage = static_cast<std::uint32_t>(g_matrixFailureStage.load(std::memory_order_acquire));
    diagnostics.lastError = static_cast<std::uint32_t>(g_lastError.load(std::memory_order_acquire));
    diagnostics.clientBase = static_cast<std::uint32_t>(g_clientBaseDiagnostic.load(std::memory_order_acquire));
    diagnostics.engineBase = static_cast<std::uint32_t>(g_engineBaseDiagnostic.load(std::memory_order_acquire));
    diagnostics.matrixAddress = static_cast<std::uint32_t>(g_matrixAddress.load(std::memory_order_acquire));
    diagnostics.matrixRva = static_cast<std::uint32_t>(g_matrixRva.load(std::memory_order_acquire));
    diagnostics.scanComplete = g_scanComplete.load(std::memory_order_acquire) ? 1 : 0;
    diagnostics.deviceLost = g_deviceLost.load(std::memory_order_acquire) ? 1 : 0;
    diagnostics.engineViewRootRva = static_cast<std::uint32_t>(g_engineViewRootRva.load(std::memory_order_acquire));
    diagnostics.viewRootCheckOffset = static_cast<std::uint32_t>(g_viewRootCheckOffset.load(std::memory_order_acquire));
    diagnostics.viewRootExpectedMethodRva = static_cast<std::uint32_t>(g_viewRootExpectedMethodRva.load(std::memory_order_acquire));
    diagnostics.viewCountOffset = static_cast<std::uint32_t>(g_viewCountOffset.load(std::memory_order_acquire));
    diagnostics.viewArrayPointerOffset = static_cast<std::uint32_t>(g_viewArrayPointerOffset.load(std::memory_order_acquire));
    diagnostics.viewSingleMatrixOffset = static_cast<std::uint32_t>(g_viewSingleMatrixOffset.load(std::memory_order_acquire));
    diagnostics.hookedPresent = g_hookedPresent.load(std::memory_order_acquire) ? 1u : 0u;
    diagnostics.hookedEndScene = g_hookedEndScene.load(std::memory_order_acquire) ? 1u : 0u;
    diagnostics.hookedPresentEx = g_hookedPresentEx.load(std::memory_order_acquire) ? 1u : 0u;
    diagnostics.deviceVtable = static_cast<std::uint32_t>(g_deviceVtable.load(std::memory_order_acquire));
    diagnostics.markersDrawn = static_cast<std::uint32_t>(g_markersDrawn.load(std::memory_order_acquire));
    diagnostics.playerFlagsOffset = static_cast<std::uint32_t>(g_playerFlagsOffset.load(std::memory_order_acquire));
    diagnostics.playerViewOffsetZOffset = static_cast<std::uint32_t>(g_playerViewOffsetZOffset.load(std::memory_order_acquire));
    diagnostics.localPlayerIndex = static_cast<std::uint32_t>(g_localPlayerIndex.load(std::memory_order_acquire));
    diagnostics.localPlayer = static_cast<std::uint32_t>(g_localPlayer.load(std::memory_order_acquire));
    diagnostics.entityList = static_cast<std::uint32_t>(g_clientEntityList.load(std::memory_order_acquire));
    diagnostics.aimTarget = static_cast<std::uint32_t>(g_aimTarget.load(std::memory_order_acquire));
    diagnostics.aimFov = static_cast<std::uint32_t>(std::lround(g_aimTargetFov.load(std::memory_order_acquire) * 100.0f));
    return diagnostics;
}


void PublishDiagnosticsSnapshot() {
    if (!g_modulesInitialized.load(std::memory_order_acquire) || !g_sharedSettings ||
        !g_diagnosticsBlock) {
        synergylog::Write(g_module, L"SynergyInternal.log",
            "Diagnostics publish skipped: initialization incomplete modules_ready=%u settings=%p diagnostics=%p",
            g_modulesInitialized.load(std::memory_order_acquire) ? 1u : 0u,
            g_sharedSettings, g_diagnosticsBlock);
        return;
    }
    InternalDiagnosticsHeader* header = g_diagnosticsBlock;
    const SIZE_T mappedSize = g_diagnosticsMappedSize;
    if (!IsInternalDiagnosticsLayoutValid(header, mappedSize)) {
        synergylog::Write(g_module, L"SynergyInternal.log",
            "Diagnostics write skipped: invalid layout base=%p mapped_size=%llu",
            header, static_cast<unsigned long long>(mappedSize));
        return;
    }
    if (!IsDiagnosticsWriteAllowed(&header->sequence, sizeof(header->sequence), 0, "sequence_read") ||
        !IsDiagnosticsWriteAllowed(&header->activeSlot, sizeof(header->activeSlot), 0, "active_slot_read")) return;
    const LONG sequence = InterlockedCompareExchange(&header->sequence, 0, 0);
    if ((sequence & 1) != 0) return;
    const LONG active = InterlockedCompareExchange(&header->activeSlot, 0, 0);
    if (active < 0 || active >= static_cast<LONG>(kDiagnosticsSlotCount)) {
        synergylog::Write(g_module, L"SynergyInternal.log",
            "Diagnostics active slot invalid base=%p mapped_size=%llu active=%ld slot_count=%lu",
            header, static_cast<unsigned long long>(mappedSize), active, header->slotCount);
        return;
    }
    const std::uint32_t next = (static_cast<std::uint32_t>(active) + 1u) % kDiagnosticsSlotCount;
    if (next >= g_diagnosticsSlots.size()) return;
    InternalDiagnostics* slot = g_diagnosticsSlots[next];
    const InternalDiagnostics snapshot = BuildDiagnosticsSnapshot();
    if (!IsDiagnosticsWriteAllowed(&header->sequence, sizeof(header->sequence), next, "sequence_begin") ||
        !IsDiagnosticsWriteAllowed(slot, sizeof(snapshot), next, "snapshot") ||
        !IsDiagnosticsWriteAllowed(&header->activeSlot, sizeof(header->activeSlot), next, "active_slot") ||
        !IsDiagnosticsWriteAllowed(&header->sequence, sizeof(header->sequence), next, "sequence_end")) return;
    const auto baseAddress = reinterpret_cast<std::uintptr_t>(header);
    const auto slotAddress = reinterpret_cast<std::uintptr_t>(slot);
    const auto slotRva = slotAddress >= baseAddress ? slotAddress - baseAddress :
        std::numeric_limits<std::uintptr_t>::max();
    const unsigned long mask = 1ul << next;
    const unsigned long logged = g_diagnosticsLoggedSlots.fetch_or(mask, std::memory_order_acq_rel);
    if ((logged & mask) == 0) {
        synergylog::Write(g_module, L"SynergyInternal.log",
            "Diagnostics slot write base=%p mapped_size=%llu slot_count=%lu slot_stride=%lu slot_index=%u ptr=%p RVA=0x%llX size=%llu",
            header, static_cast<unsigned long long>(mappedSize), header->slotCount,
            header->slotStride, next, slot, static_cast<unsigned long long>(slotRva),
            static_cast<unsigned long long>(sizeof(snapshot)));
    }
    if (!WriteDiagnosticsLong(&header->sequence, sequence + 1, next, "sequence_begin")) return;
    if (!IsDiagnosticsWriteAllowed(slot, sizeof(snapshot), next, "snapshot")) {
        WriteDiagnosticsLong(&header->sequence, sequence + 2, next, "sequence_recover");
        return;
    }
    std::memcpy(slot, &snapshot, sizeof(snapshot));
    MemoryBarrier();
    if (!WriteDiagnosticsLong(&header->activeSlot, static_cast<LONG>(next), next, "active_slot")) {
        WriteDiagnosticsLong(&header->sequence, sequence + 2, next, "sequence_recover");
        return;
    }
    WriteDiagnosticsLong(&header->sequence, sequence + 2, next, "sequence_end");
}

const char* ExceptionName(DWORD code) {
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION: return "EXCEPTION_ACCESS_VIOLATION";
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return "EXCEPTION_ARRAY_BOUNDS_EXCEEDED";
        case EXCEPTION_BREAKPOINT: return "EXCEPTION_BREAKPOINT";
        case EXCEPTION_DATATYPE_MISALIGNMENT: return "EXCEPTION_DATATYPE_MISALIGNMENT";
        case EXCEPTION_FLT_DIVIDE_BY_ZERO: return "EXCEPTION_FLT_DIVIDE_BY_ZERO";
        case EXCEPTION_ILLEGAL_INSTRUCTION: return "EXCEPTION_ILLEGAL_INSTRUCTION";
        case EXCEPTION_IN_PAGE_ERROR: return "EXCEPTION_IN_PAGE_ERROR";
        case EXCEPTION_INT_DIVIDE_BY_ZERO: return "EXCEPTION_INT_DIVIDE_BY_ZERO";
        case EXCEPTION_STACK_OVERFLOW: return "EXCEPTION_STACK_OVERFLOW";
        default: return "UNKNOWN_EXCEPTION";
    }
}

bool GetImageRange(HMODULE module, std::uintptr_t& base, std::uint32_t& size) {
    if (!module) return false;
    MEMORY_BASIC_INFORMATION memory{};
    if (!VirtualQuery(module, &memory, sizeof(memory)) || memory.State != MEM_COMMIT) return false;
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(module);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0) return false;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS32*>(reinterpret_cast<std::uint8_t*>(module) + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC) return false;
    base = reinterpret_cast<std::uintptr_t>(module);
    size = nt->OptionalHeader.SizeOfImage;
    return size != 0;
}

LONG WINAPI InternalExceptionFilter(EXCEPTION_POINTERS* pointers) {
    const DWORD code = pointers && pointers->ExceptionRecord ? pointers->ExceptionRecord->ExceptionCode : 0;
    const std::uintptr_t address = pointers && pointers->ExceptionRecord ?
        reinterpret_cast<std::uintptr_t>(pointers->ExceptionRecord->ExceptionAddress) : 0;
    const struct ModuleItem {
        const char* name;
        HMODULE handle;
    } modules[] = {
        {"SynergyInternal.dll", g_module},
        {"d3d9.dll", GetModuleHandleW(L"d3d9.dll")},
        {"client.dll", GetModuleHandleW(L"client.dll")},
        {"engine.dll", GetModuleHandleW(L"engine.dll")}
    };

    const char* moduleName = "unknown";
    std::uintptr_t moduleBase = 0;
    std::uint32_t moduleSize = 0;
    for (const auto& item : modules) {
        std::uintptr_t base = 0;
        std::uint32_t size = 0;
        if (GetImageRange(item.handle, base, size) && address >= base && address < base + size) {
            moduleName = item.name;
            moduleBase = base;
            moduleSize = size;
            break;
        }
    }

    char details[2200]{};
    const unsigned long rva = moduleBase ? static_cast<unsigned long>(address - moduleBase) : 0;
#ifdef _M_IX86
    const CONTEXT* context = pointers ? pointers->ContextRecord : nullptr;
    if (context) {
        _snprintf_s(details, sizeof(details), _TRUNCATE,
            "UNHANDLED %s code=0x%08lX address=0x%08lX module=%s base=0x%08lX size=0x%08lX RVA=0x%08lX EIP=0x%08lX ESP=0x%08lX EBP=0x%08lX EAX=0x%08lX EBX=0x%08lX ECX=0x%08lX EDX=0x%08lX ESI=0x%08lX EDI=0x%08lX EFLAGS=0x%08lX",
            ExceptionName(code), code, static_cast<unsigned long>(address), moduleName,
            static_cast<unsigned long>(moduleBase), static_cast<unsigned long>(moduleSize), rva,
            context->Eip, context->Esp, context->Ebp, context->Eax, context->Ebx,
            context->Ecx, context->Edx, context->Esi, context->Edi, context->EFlags);
    } else
#endif
    {
        _snprintf_s(details, sizeof(details), _TRUNCATE,
            "UNHANDLED %s code=0x%08lX address=0x%08lX module=%s base=0x%08lX size=0x%08lX RVA=0x%08lX",
            ExceptionName(code), code, static_cast<unsigned long>(address), moduleName,
            static_cast<unsigned long>(moduleBase), static_cast<unsigned long>(moduleSize), rva);
    }

    if (pointers && pointers->ExceptionRecord && code == EXCEPTION_ACCESS_VIOLATION &&
        pointers->ExceptionRecord->NumberParameters >= 2) {
        const ULONG_PTR operation = pointers->ExceptionRecord->ExceptionInformation[0];
        const ULONG_PTR target = pointers->ExceptionRecord->ExceptionInformation[1];
        const std::size_t length = std::strlen(details);
        _snprintf_s(details + length, sizeof(details) - length, _TRUNCATE,
            " access=%s target=0x%08lX",
            operation == 0 ? "read" : operation == 1 ? "write" : "execute",
            static_cast<unsigned long>(target));
    }

    synergylog::WriteCrash(g_module, details);
    return EXCEPTION_CONTINUE_SEARCH;
}

void InstallExceptionFilter() {
    bool expected = false;
    if (!g_crashFilterInstalled.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) return;
    g_previousExceptionFilter = SetUnhandledExceptionFilter(InternalExceptionFilter);
    synergylog::Write(g_module, L"SynergyInternal.log", "Unhandled exception filter installed");
}

void RemoveExceptionFilter() {
    if (!g_crashFilterInstalled.exchange(false, std::memory_order_acq_rel)) return;
    const LPTOP_LEVEL_EXCEPTION_FILTER current = SetUnhandledExceptionFilter(g_previousExceptionFilter);
    if (current != InternalExceptionFilter) SetUnhandledExceptionFilter(current);
    synergylog::Write(g_module, L"SynergyInternal.log", "Unhandled exception filter restored");
}

void LogTargetModules() {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, GetCurrentProcessId());
    if (snapshot == INVALID_HANDLE_VALUE) {
        synergylog::Write(g_module, L"SynergyInternal.log", "Module snapshot failed error=%lu", GetLastError());
        return;
    }
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Module32FirstW(snapshot, &entry)) {
        do {
            if (_wcsicmp(entry.szModule, L"client.dll") == 0 ||
                _wcsicmp(entry.szModule, L"engine.dll") == 0 ||
                _wcsicmp(entry.szModule, L"d3d9.dll") == 0) {
                char name[64]{};
                WideCharToMultiByte(CP_UTF8, 0, entry.szModule, -1, name,
                    static_cast<int>(sizeof(name)), nullptr, nullptr);
                synergylog::Write(g_module, L"SynergyInternal.log",
                    "module=%s base=0x%08lX size=0x%08lX", name,
                    static_cast<unsigned long>(reinterpret_cast<std::uintptr_t>(entry.modBaseAddr)),
                    static_cast<unsigned long>(entry.modBaseSize));
            }
        } while (Module32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
}

std::wstring ModuleDirectory() {
    std::wstring path(32768, L'\0');
    const DWORD length = GetModuleFileNameW(g_module, path.data(), static_cast<DWORD>(path.size()));
    path.resize(length);
    return std::filesystem::path(path).parent_path().wstring();
}

std::array<unsigned char, 7> Glyph(wchar_t value) {
    switch (value) {
        case L'A': return {14,17,17,31,17,17,17};
        case L'B': return {30,17,17,30,17,17,30};
        case L'C': return {14,17,16,16,16,17,14};
        case L'D': return {30,17,17,17,17,17,30};
        case L'E': return {31,16,16,30,16,16,31};
        case L'F': return {31,16,16,30,16,16,16};
        case L'G': return {14,17,16,23,17,17,15};
        case L'H': return {17,17,17,31,17,17,17};
        case L'I': return {31,4,4,4,4,4,31};
        case L'J': return {7,2,2,2,18,18,12};
        case L'K': return {17,18,20,24,20,18,17};
        case L'L': return {16,16,16,16,16,16,31};
        case L'M': return {17,27,21,21,17,17,17};
        case L'N': return {17,25,21,19,17,17,17};
        case L'O': return {14,17,17,17,17,17,14};
        case L'P': return {30,17,17,30,16,16,16};
        case L'Q': return {14,17,17,17,21,18,13};
        case L'R': return {30,17,17,30,20,18,17};
        case L'S': return {15,16,16,14,1,1,30};
        case L'T': return {31,4,4,4,4,4,4};
        case L'U': return {17,17,17,17,17,17,14};
        case L'V': return {17,17,17,17,17,10,4};
        case L'W': return {17,17,17,21,21,21,10};
        case L'X': return {17,17,10,4,10,17,17};
        case L'Y': return {17,17,10,4,4,4,4};
        case L'Z': return {31,1,2,4,8,16,31};
        case L'0': return {14,17,19,21,25,17,14};
        case L'1': return {4,12,4,4,4,4,14};
        case L'2': return {14,17,1,2,4,8,31};
        case L'3': return {30,1,1,14,1,1,30};
        case L'4': return {2,6,10,18,31,2,2};
        case L'5': return {31,16,16,30,1,1,30};
        case L'6': return {14,16,16,30,17,17,14};
        case L'7': return {31,1,2,4,8,8,8};
        case L'8': return {14,17,17,14,17,17,14};
        case L'9': return {14,17,17,15,1,1,14};
        case L'|': return {4,4,4,4,4,4,4};
        case L'/': return {1,2,2,4,8,8,16};
        case L'-': return {0,0,0,31,0,0,0};
        case L'.': return {0,0,0,0,0,12,12};
        case L':': return {0,12,12,0,12,12,0};
        case L' ': return {0,0,0,0,0,0,0};
        default: return {31,17,5,4,4,0,4};
    }
}

void AddVertex(std::vector<Vertex>& vertices, float x, float y, D3DCOLOR color) {
    vertices.push_back({x, y, 0.0f, 1.0f, color});
}

void AddLine(std::vector<Vertex>& vertices, float x1, float y1, float x2, float y2, D3DCOLOR color) {
    AddVertex(vertices, x1, y1, color);
    AddVertex(vertices, x2, y2, color);
}

void AddGlyph(std::vector<Vertex>& vertices, wchar_t value, float x, float y, float scale, D3DCOLOR color) {
    const auto rows = Glyph(value);
    for (int row = 0; row < 7; ++row) {
        for (int column = 0; column < 5; ++column) {
            if ((rows[row] & (1 << (4 - column))) == 0) continue;
            const float left = x + static_cast<float>(column) * scale;
            const float top = y + static_cast<float>(row) * scale;
            const float right = left + scale;
            const float bottom = top + scale;
            AddVertex(vertices, left, top, color);
            AddVertex(vertices, right, top, color);
            AddVertex(vertices, right, bottom, color);
            AddVertex(vertices, left, top, color);
            AddVertex(vertices, right, bottom, color);
            AddVertex(vertices, left, bottom, color);
        }
    }
}

void AddText(std::vector<Vertex>& vertices, const std::wstring& text, float x, float y, float scale, D3DCOLOR color) {
    float cursor = x;
    const std::size_t count = std::min<std::size_t>(text.size(), 56);
    for (std::size_t index = 0; index < count; ++index) {
        wchar_t value = text[index];
        if (value >= L'a' && value <= L'z') value = static_cast<wchar_t>(value - L'a' + L'A');
        if (value == L'—' || value == L'–') value = L'-';
        if (value < 32 || value > 126) value = L'?';
        AddGlyph(vertices, value, cursor, y, scale, color);
        cursor += scale * 6.0f;
    }
}

bool RenderFrame(IDirect3DDevice9* device) {
    if (!g_visible.load(std::memory_order_acquire) ||
        g_deviceLost.load(std::memory_order_acquire)) return false;
    auto frame = g_frame.load(std::memory_order_acquire);
    if (!frame || (frame->markers.empty() && !frame->showFovCircle)) {
        g_markersDrawn.store(0, std::memory_order_release);
        return false;
    }
    if (FAILED(device->TestCooperativeLevel())) return false;

    IDirect3DStateBlock9* state = nullptr;
    if (FAILED(device->CreateStateBlock(D3DSBT_ALL, &state)) || !state) return false;
    if (FAILED(state->Capture())) {
        state->Release();
        return false;
    }

    device->SetVertexShader(nullptr);
    device->SetPixelShader(nullptr);
    device->SetTexture(0, nullptr);
    device->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    device->SetRenderState(D3DRS_LIGHTING, FALSE);
    device->SetRenderState(D3DRS_ZENABLE, FALSE);
    device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    device->SetRenderState(D3DRS_FOGENABLE, FALSE);

    std::vector<Vertex> lines;
    std::vector<Vertex> text;
    lines.reserve(frame->markers.size() * 48);
    text.reserve(frame->markers.size() * 2400);

    for (const auto& marker : frame->markers) {
        const D3DCOLOR color = marker.friendly ? D3DCOLOR_ARGB(255, 70, 160, 255) : D3DCOLOR_ARGB(255, 90, 220, 150);
        if (frame->style == BoxStyle::TwoD || marker.use2D) {
            const float left = static_cast<float>(marker.bounds.left);
            const float top = static_cast<float>(marker.bounds.top);
            const float right = static_cast<float>(marker.bounds.right);
            const float bottom = static_cast<float>(marker.bounds.bottom);
            AddLine(lines, left, top, right, top, color);
            AddLine(lines, right, top, right, bottom, color);
            AddLine(lines, right, bottom, left, bottom, color);
            AddLine(lines, left, bottom, left, top, color);
        } else {
            for (std::size_t point = 0; point + 1 < marker.edgeCount; point += 2) {
                AddLine(lines,
                    static_cast<float>(marker.edges[point].x),
                    static_cast<float>(marker.edges[point].y),
                    static_cast<float>(marker.edges[point + 1].x),
                    static_cast<float>(marker.edges[point + 1].y),
                    color);
            }
        }

        if (marker.showLabel) {
            std::wstring label = marker.name;
            if (!marker.details.empty()) label += L" | " + marker.details;
            const float x = static_cast<float>(marker.bounds.left);
            const float y = static_cast<float>(marker.bounds.top) - 10.0f;
            AddText(text, label, x + 1.0f, y + 1.0f, 1.3f, D3DCOLOR_ARGB(230, 0, 0, 0));
            AddText(text, label, x, y, 1.3f, marker.friendly ?
                D3DCOLOR_ARGB(255, 110, 190, 255) : D3DCOLOR_ARGB(255, 242, 246, 255));
        }
    }

    if (frame->showFovCircle && std::isfinite(frame->fovRadius) && frame->fovRadius > 1.0f &&
        frame->width > 0 && frame->height > 0) {
        constexpr int segments = 72;
        const float centerX = static_cast<float>(frame->width) * 0.5f;
        const float centerY = static_cast<float>(frame->height) * 0.5f;
        for (int index = 0; index < segments; ++index) {
            const float a0 = static_cast<float>(index) * 6.28318530718f / segments;
            const float a1 = static_cast<float>(index + 1) * 6.28318530718f / segments;
            AddLine(lines,
                centerX + std::cos(a0) * frame->fovRadius,
                centerY + std::sin(a0) * frame->fovRadius,
                centerX + std::cos(a1) * frame->fovRadius,
                centerY + std::sin(a1) * frame->fovRadius,
                D3DCOLOR_ARGB(210, 235, 235, 245));
        }
    }

    bool drew = false;
    if (!lines.empty()) {
        drew = SUCCEEDED(device->DrawPrimitiveUP(D3DPT_LINELIST,
            static_cast<UINT>(lines.size() / 2), lines.data(), sizeof(Vertex))) || drew;
    }
    if (!text.empty()) {
        drew = SUCCEEDED(device->DrawPrimitiveUP(D3DPT_TRIANGLELIST,
            static_cast<UINT>(text.size() / 3), text.data(), sizeof(Vertex))) || drew;
    }

    state->Apply();
    state->Release();
    g_markersDrawn.store(drew ? static_cast<unsigned long>(frame->markers.size()) : 0ul,
        std::memory_order_release);
    return drew;
}
void EnterHook() {
    g_activeHooks.fetch_add(1, std::memory_order_acq_rel);
}

void LeaveHook() {
    g_activeHooks.fetch_sub(1, std::memory_order_acq_rel);
}

HRESULT STDMETHODCALLTYPE HookCreateDevice(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
HRESULT STDMETHODCALLTYPE HookCreateDeviceEx(IDirect3D9Ex*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, D3DDISPLAYMODEEX*, IDirect3DDevice9Ex**);
HRESULT STDMETHODCALLTYPE HookPresent(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
HRESULT STDMETHODCALLTYPE HookPresentEx(IDirect3DDevice9Ex*, const RECT*, const RECT*, HWND, const RGNDATA*, DWORD);
HRESULT STDMETHODCALLTYPE HookEndScene(IDirect3DDevice9*);
HRESULT STDMETHODCALLTYPE HookReset(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
HRESULT STDMETHODCALLTYPE HookResetEx(IDirect3DDevice9Ex*, D3DPRESENT_PARAMETERS*, D3DDISPLAYMODEEX*);

bool IsReadableAddress(const void* address, std::size_t size) {
    if (!address || size == 0) return false;
    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQuery(address, &info, sizeof(info)) || info.State != MEM_COMMIT ||
        (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0) return false;
    const auto begin = reinterpret_cast<std::uintptr_t>(address);
    const auto end = begin + size;
    const auto regionBegin = reinterpret_cast<std::uintptr_t>(info.BaseAddress);
    const auto regionEnd = regionBegin + info.RegionSize;
    return end >= begin && begin >= regionBegin && end <= regionEnd;
}

bool IsExecutableAddress(const void* address) {
    if (!IsReadableAddress(address, 1)) return false;
    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQuery(address, &info, sizeof(info))) return false;
    const DWORD protection = info.Protect & 0xFF;
    return protection == PAGE_EXECUTE || protection == PAGE_EXECUTE_READ ||
        protection == PAGE_EXECUTE_READWRITE || protection == PAGE_EXECUTE_WRITECOPY;
}

void DescribeAddressModule(const void* address, wchar_t* output, size_t capacity) {
    if (!output || capacity == 0) return;
    output[0] = L'\0';
    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQuery(address, &info, sizeof(info)) || info.State != MEM_COMMIT) {
        wcscpy_s(output, capacity, L"unmapped");
        return;
    }
    HMODULE module = static_cast<HMODULE>(info.AllocationBase);
    if (module && GetModuleFileNameW(module, output, static_cast<DWORD>(capacity)) != 0) return;
    if (info.Type == MEM_PRIVATE) wcscpy_s(output, capacity, L"MEM_PRIVATE");
    else if (info.Type == MEM_MAPPED) wcscpy_s(output, capacity, L"MEM_MAPPED");
    else wcscpy_s(output, capacity, L"unknown");
}

bool PatchSlot(void** slot, void* replacement, void** original, std::vector<ImportPatch>& collection,
    const char* factoryName = nullptr, const void* exportAddress = nullptr) {
    if (!slot || !replacement || (reinterpret_cast<std::uintptr_t>(slot) % alignof(void*)) != 0 ||
        !IsReadableAddress(slot, sizeof(void*)) || !IsExecutableAddress(replacement)) {
        synergylog::Write(g_module, L"SynergyInternal.log",
            "hook rejected slot=%p replacement=%p readable=%u replacement_executable=%u",
            slot, replacement, IsReadableAddress(slot, sizeof(void*)) ? 1u : 0u,
            IsExecutableAddress(replacement) ? 1u : 0u);
        return false;
    }

    std::lock_guard<std::mutex> lock(g_patchMutex);
    const auto existing = std::find_if(collection.begin(), collection.end(),
        [&](const ImportPatch& item) { return item.slot == slot; });
    if (existing != collection.end()) return *slot == replacement;

    void* current = *slot;
    if (current == replacement) return true;
    if (!IsExecutableAddress(current)) {
        synergylog::Write(g_module, L"SynergyInternal.log",
            "hook rejected non-executable original slot=%p value=%p", slot, current);
        return false;
    }

    DWORD previousProtection = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_EXECUTE_READWRITE, &previousProtection)) {
        synergylog::Write(g_module, L"SynergyInternal.log",
            "VirtualProtect failed slot=%p size=%u error=%lu", slot,
            static_cast<unsigned int>(sizeof(void*)), GetLastError());
        return false;
    }

    try {
        collection.push_back({slot, current, replacement});
    } catch (...) {
        DWORD ignored = 0;
        VirtualProtect(slot, sizeof(void*), previousProtection, &ignored);
        synergylog::Write(g_module, L"SynergyInternal.log", "Hook tracking allocation failed slot=%p", slot);
        return false;
    }

    if (original && !*original) *original = current;
    InterlockedExchangePointer(reinterpret_cast<void* volatile*>(slot), replacement);
    DWORD ignored = 0;
    const BOOL restored = VirtualProtect(slot, sizeof(void*), previousProtection, &ignored);
    const DWORD restoreError = restored ? ERROR_SUCCESS : GetLastError();
    synergylog::Write(g_module, L"SynergyInternal.log",
        "hook installed slot=%p old=%p new=%p old_protect=0x%08lX protection_restored=%u error=%lu",
        slot, current, replacement, previousProtection, restored ? 1u : 0u, restoreError);
    if (factoryName) {
        synergylog::Write(g_module, L"SynergyInternal.log",
            "factory export IAT hook function=%s export=%p slot=%p old=%p new=%p protect=0x%08lX restored=%u",
            factoryName, exportAddress, slot, current, replacement, previousProtection, restored ? 1u : 0u);
    }
    return restored != FALSE;
}

bool PatchVtable(void* object, std::size_t index, void* replacement, void** original) {
    if (!IsReadableAddress(object, sizeof(void*))) {
        synergylog::Write(g_module, L"SynergyInternal.log",
            "vtable object invalid object=%p index=%llu", object, static_cast<unsigned long long>(index));
        return false;
    }

    void** table = *reinterpret_cast<void***>(object);
    const std::size_t tableBytes = (index + 1) * sizeof(void*);
    if (!table || !IsReadableAddress(table, tableBytes)) {
        synergylog::Write(g_module, L"SynergyInternal.log",
            "vtable rejected object=%p table=%p index=%llu table_bytes=%llu readable=%u",
            object, table, static_cast<unsigned long long>(index),
            static_cast<unsigned long long>(tableBytes),
            table && IsReadableAddress(table, tableBytes) ? 1u : 0u);
        return false;
    }

    wchar_t modulePath[1024]{};
    DescribeAddressModule(table, modulePath, _countof(modulePath));
    void* current = table[index];
    const bool executable = IsExecutableAddress(current);
    synergylog::Write(g_module, L"SynergyInternal.log",
        "vtable slot object=%p table=%p module=%ls index=%llu function=%p executable=%u",
        object, table, modulePath, static_cast<unsigned long long>(index), current, executable ? 1u : 0u);
    if (!executable) return false;
    return PatchSlot(&table[index], replacement, original, g_vtablePatches);
}

void* OriginalForVtable(void* object, std::size_t index, void* fallback) {
    if (!IsReadableAddress(object, sizeof(void*))) return fallback;
    void** table = *reinterpret_cast<void***>(object);
    if (!table || !IsReadableAddress(&table[index], sizeof(void*))) return fallback;
    void** slot = &table[index];
    std::lock_guard<std::mutex> lock(g_patchMutex);
    const auto found = std::find_if(g_vtablePatches.begin(), g_vtablePatches.end(),
        [&](const ImportPatch& patch) { return patch.slot == slot; });
    return found == g_vtablePatches.end() ? fallback : found->original;
}

bool PatchDevice(IDirect3DDevice9* device, bool isEx) {
    if (!device || !IsReadableAddress(device, sizeof(void*))) return false;
    void** table = *reinterpret_cast<void***>(device);
    if (!table || !IsReadableAddress(table, (isEx ? 133u : 43u) * sizeof(void*))) return false;
    const bool present = PatchVtable(device, 17, reinterpret_cast<void*>(&HookPresent),
        reinterpret_cast<void**>(&g_originalPresent));
    const bool endScene = PatchVtable(device, 42, reinterpret_cast<void*>(&HookEndScene),
        reinterpret_cast<void**>(&g_originalEndScene));
    const bool reset = PatchVtable(device, 16, reinterpret_cast<void*>(&HookReset),
        reinterpret_cast<void**>(&g_originalReset));
    bool presentEx = false;
    bool resetEx = false;
    if (isEx) {
        presentEx = PatchVtable(device, 121, reinterpret_cast<void*>(&HookPresentEx),
            reinterpret_cast<void**>(&g_originalPresentEx));
        resetEx = PatchVtable(device, 132, reinterpret_cast<void*>(&HookResetEx),
            reinterpret_cast<void**>(&g_originalResetEx));
    }
    const bool installed = present || endScene || presentEx;
    g_hookedPresent.store(present || g_hookedPresent.load(std::memory_order_acquire), std::memory_order_release);
    g_hookedEndScene.store(endScene || g_hookedEndScene.load(std::memory_order_acquire), std::memory_order_release);
    g_hookedPresentEx.store(presentEx || g_hookedPresentEx.load(std::memory_order_acquire), std::memory_order_release);
    g_deviceVtable.store(reinterpret_cast<std::uintptr_t>(table), std::memory_order_release);
    if (installed) g_hookInstalled.store(true, std::memory_order_release);
    wchar_t modulePath[1024]{};
    DescribeAddressModule(table, modulePath, _countof(modulePath));
    synergylog::Write(g_module, L"SynergyInternal.log",
        "device hooks device=%p vtable=%p module=%ls ex=%u Present[index=17]=%u EndScene[index=42]=%u Reset[index=16]=%u PresentEx[index=121]=%u ResetEx[index=132]=%u original_present=%p original_end_scene=%p original_reset=%p original_present_ex=%p original_reset_ex=%p",
        device, table, modulePath, isEx ? 1u : 0u, present ? 1u : 0u,
        endScene ? 1u : 0u, reset ? 1u : 0u, presentEx ? 1u : 0u, resetEx ? 1u : 0u,
        OriginalForVtable(device, 17, reinterpret_cast<void*>(g_originalPresent)),
        OriginalForVtable(device, 42, reinterpret_cast<void*>(g_originalEndScene)),
        OriginalForVtable(device, 16, reinterpret_cast<void*>(g_originalReset)),
        isEx ? OriginalForVtable(device, 121, reinterpret_cast<void*>(g_originalPresentEx)) : nullptr,
        isEx ? OriginalForVtable(device, 132, reinterpret_cast<void*>(g_originalResetEx)) : nullptr);
    return installed;
}

LRESULT CALLBACK D3DProbeWindowProcedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    return DefWindowProcW(window, message, wParam, lParam);
}

HWND CreateD3DProbeWindow() {
    if (!g_probeWindowClassRegistered) {
        WNDCLASSW cls{};
        cls.lpfnWndProc = D3DProbeWindowProcedure;
        cls.hInstance = g_module;
        cls.lpszClassName = L"SynergyOverlay036D3DProbe";
        if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return nullptr;
        g_probeWindowClassRegistered = true;
    }
    return CreateWindowExW(0, L"SynergyOverlay036D3DProbe", L"", WS_POPUP,
        0, 0, 64, 64, nullptr, nullptr, g_module, nullptr);
}

bool ProbeDeviceFromFactory(IDirect3D9* baseFactory, IDirect3D9Ex* exFactory, const char* source) {
    std::lock_guard<std::mutex> guard(g_deviceProbeMutex);
    if (g_stop.load(std::memory_order_acquire)) return false;
    void* factoryObject = exFactory ? static_cast<void*>(exFactory) : static_cast<void*>(baseFactory);
    if (!IsReadableAddress(factoryObject, sizeof(void*))) return false;
    void** factoryVtable = *reinterpret_cast<void***>(factoryObject);
    if (!factoryVtable || !IsReadableAddress(factoryVtable, 21 * sizeof(void*))) return false;
    const auto factoryKey = reinterpret_cast<std::uintptr_t>(factoryVtable);
    if (g_probedFactoryVtables.find(factoryKey) != g_probedFactoryVtables.end()) return true;
    HWND window = CreateD3DProbeWindow();
    if (!window) {
        synergylog::Write(g_module, L"SynergyInternal.log",
            "device probe window creation failed source=%s error=%lu",
            source ? source : "unknown", GetLastError());
        return false;
    }
    D3DPRESENT_PARAMETERS parameters{};
    parameters.BackBufferWidth = 64;
    parameters.BackBufferHeight = 64;
    parameters.BackBufferFormat = D3DFMT_UNKNOWN;
    parameters.BackBufferCount = 1;
    parameters.MultiSampleType = D3DMULTISAMPLE_NONE;
    parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    parameters.hDeviceWindow = window;
    parameters.Windowed = TRUE;
    parameters.PresentationInterval = D3DPRESENT_INTERVAL_DEFAULT;
    bool hooked = false;
    HRESULT status = D3DERR_NOTAVAILABLE;
    if (exFactory) {
        IDirect3DDevice9Ex* device = nullptr;
        status = exFactory->CreateDeviceEx(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window,
            D3DCREATE_SOFTWARE_VERTEXPROCESSING, &parameters, nullptr, &device);
        if (SUCCEEDED(status) && device) {
            void** deviceTable = IsReadableAddress(device, sizeof(void*)) ? *reinterpret_cast<void***>(device) : nullptr;
            synergylog::Write(g_module, L"SynergyInternal.log",
                "device probe CreateDeviceEx source=%s status=0x%08lX device=%p vtable=%p",
                source ? source : "unknown", static_cast<unsigned long>(status), device, deviceTable);
            hooked = PatchDevice(device, true);
            device->Release();
        }
    }
    if (!hooked && baseFactory) {
        IDirect3DDevice9* device = nullptr;
        status = baseFactory->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window,
            D3DCREATE_SOFTWARE_VERTEXPROCESSING, &parameters, &device);
        if (SUCCEEDED(status) && device) {
            void** deviceTable = IsReadableAddress(device, sizeof(void*)) ? *reinterpret_cast<void***>(device) : nullptr;
            synergylog::Write(g_module, L"SynergyInternal.log",
                "device probe CreateDevice fallback source=%s status=0x%08lX device=%p vtable=%p",
                source ? source : "unknown", static_cast<unsigned long>(status), device, deviceTable);
            hooked = PatchDevice(device, false) || hooked;
            device->Release();
        }
    }
    DestroyWindow(window);
    if (hooked) g_probedFactoryVtables.insert(factoryKey);
    synergylog::Write(g_module, L"SynergyInternal.log",
        "device vtable class probe complete source=%s factory=%p factory_vtable=%p status=0x%08lX temporary_device_hooked=%u hooked_present=%u hooked_endscene=%u hooked_presentex=%u device_vtable=%p",
        source ? source : "unknown", factoryObject, factoryVtable, static_cast<unsigned long>(status), hooked ? 1u : 0u,
        g_hookedPresent.load(std::memory_order_acquire) ? 1u : 0u,
        g_hookedEndScene.load(std::memory_order_acquire) ? 1u : 0u,
        g_hookedPresentEx.load(std::memory_order_acquire) ? 1u : 0u,
        reinterpret_cast<void*>(g_deviceVtable.load(std::memory_order_acquire)));
    return hooked;
}

using CreateInterfaceFunction = void* (__cdecl*)(const char*, int*);
using GetLocalPlayerFunction = int (__thiscall*)(void*);
using GetClientEntityFunction = void* (__thiscall*)(void*, int);
using GetViewAnglesFunction = void (__thiscall*)(void*, float*);
using SetViewAnglesFunction = void (__thiscall*)(void*, float*);

struct InternalVector3 {
    float x;
    float y;
    float z;
};

bool InitializeSourceInterfaces() {
    if (g_gameInterfacesReady.load(std::memory_order_acquire)) return true;
    HMODULE engineModule = GetModuleHandleW(L"engine.dll");
    HMODULE clientModule = GetModuleHandleW(L"client.dll");
    auto engineCreate = engineModule ?
        reinterpret_cast<CreateInterfaceFunction>(GetProcAddress(engineModule, "CreateInterface")) : nullptr;
    auto clientCreate = clientModule ?
        reinterpret_cast<CreateInterfaceFunction>(GetProcAddress(clientModule, "CreateInterface")) : nullptr;
    if (!engineCreate || !clientCreate) {
        synergylog::Write(g_module, L"SynergyInternal.log",
            "Source interfaces unavailable engine=%p client=%p engine_CreateInterface=%p client_CreateInterface=%p",
            engineModule, clientModule, engineCreate, clientCreate);
        return false;
    }
    struct InterfaceCandidate {
        const char* name;
        void* object;
        int result;
    };
    const char* engineNames[] = {"VEngineClient014", "VEngineClient013", "VEngineClient012"};
    const char* entityNames[] = {"VClientEntityList003", "VClientEntityList002"};
    InterfaceCandidate engineCandidate{"unresolved", nullptr, -1};
    InterfaceCandidate entityCandidate{"unresolved", nullptr, -1};
    for (const char* name : engineNames) {
        int result = -1;
        void* object = engineCreate(name, &result);
        if (object && IsReadableAddress(object, sizeof(void*))) {
            engineCandidate = {name, object, result};
            break;
        }
    }
    for (const char* name : entityNames) {
        int result = -1;
        void* object = clientCreate(name, &result);
        if (object && IsReadableAddress(object, sizeof(void*))) {
            entityCandidate = {name, object, result};
            break;
        }
    }
    if (!engineCandidate.object || !entityCandidate.object) {
        synergylog::Write(g_module, L"SynergyInternal.log",
            "Source interface creation failed engine_interface=%s object=%p result=%d entity_interface=%s object=%p result=%d",
            engineCandidate.name, engineCandidate.object, engineCandidate.result,
            entityCandidate.name, entityCandidate.object, entityCandidate.result);
        return false;
    }
    void* engineClient = engineCandidate.object;
    void* entityList = entityCandidate.object;
    void** engineVtable = *reinterpret_cast<void***>(engineClient);
    void** entityListVtable = *reinterpret_cast<void***>(entityList);
    if (!engineVtable || !entityListVtable ||
        !IsReadableAddress(engineVtable, 21 * sizeof(void*)) ||
        !IsReadableAddress(entityListVtable, 4 * sizeof(void*)) ||
        !IsExecutableAddress(engineVtable[12]) ||
        !IsExecutableAddress(engineVtable[19]) ||
        !IsExecutableAddress(engineVtable[20]) ||
        !IsExecutableAddress(entityListVtable[3])) {
        synergylog::Write(g_module, L"SynergyInternal.log",
            "Source interface vtable validation failed engine_interface=%s engine=%p engine_vtable=%p entity_interface=%s entity_list=%p entity_vtable=%p",
            engineCandidate.name, engineClient, engineVtable, entityCandidate.name, entityList, entityListVtable);
        return false;
    }
    g_engineInterfaceName = engineCandidate.name;
    g_entityListInterfaceName = entityCandidate.name;
    g_engineClient.store(reinterpret_cast<std::uintptr_t>(engineClient), std::memory_order_release);
    g_clientEntityList.store(reinterpret_cast<std::uintptr_t>(entityList), std::memory_order_release);
    g_gameInterfacesReady.store(true, std::memory_order_release);
    synergylog::Write(g_module, L"SynergyInternal.log",
        "Source interfaces ready engine_interface=%s object=%p vtable=%p GetLocalPlayer=+12 GetViewAngles=+19 SetViewAngles=+20 entity_interface=%s object=%p vtable=%p GetClientEntity=+3",
        g_engineInterfaceName, engineClient, engineVtable, g_entityListInterfaceName, entityList, entityListVtable);
    return true;
}

void* RefreshLocalPlayer() {
    if (!g_gameInterfacesReady.load(std::memory_order_acquire)) return nullptr;
    void* engineClient = reinterpret_cast<void*>(g_engineClient.load(std::memory_order_acquire));
    void* entityList = reinterpret_cast<void*>(g_clientEntityList.load(std::memory_order_acquire));
    if (!IsReadableAddress(engineClient, sizeof(void*)) || !IsReadableAddress(entityList, sizeof(void*))) return nullptr;
    void** engineVtable = *reinterpret_cast<void***>(engineClient);
    void** entityVtable = *reinterpret_cast<void***>(entityList);
    if (!IsReadableAddress(engineVtable, 13 * sizeof(void*)) ||
        !IsReadableAddress(entityVtable, 4 * sizeof(void*))) return nullptr;
    auto getLocalPlayer = reinterpret_cast<GetLocalPlayerFunction>(engineVtable[12]);
    auto getClientEntity = reinterpret_cast<GetClientEntityFunction>(entityVtable[3]);
    if (!IsExecutableAddress(reinterpret_cast<void*>(getLocalPlayer)) ||
        !IsExecutableAddress(reinterpret_cast<void*>(getClientEntity))) return nullptr;
    const int index = getLocalPlayer(engineClient);
    void* localPlayer = index > 0 ? getClientEntity(entityList, index) : nullptr;
    if (!localPlayer || !IsReadableAddress(localPlayer, sizeof(void*))) {
        g_localPlayerIndex.store(index > 0 ? static_cast<unsigned long>(index) : 0ul, std::memory_order_release);
        g_localPlayer.store(0, std::memory_order_release);
        return nullptr;
    }
    const auto previous = g_localPlayer.load(std::memory_order_acquire);
    g_localPlayerIndex.store(static_cast<unsigned long>(index), std::memory_order_release);
    g_localPlayer.store(reinterpret_cast<std::uintptr_t>(localPlayer), std::memory_order_release);
    if (previous != reinterpret_cast<std::uintptr_t>(localPlayer)) {
        synergylog::Write(g_module, L"SynergyInternal.log",
            "local player resolved index=%d entity=%p entity_list_interface=%p flags_offset=0x%llX view_offset_z=0x%llX",
            index, localPlayer, reinterpret_cast<void*>(g_clientEntityList.load(std::memory_order_acquire)),
            static_cast<unsigned long long>(g_playerFlagsOffset.load(std::memory_order_acquire)),
            static_cast<unsigned long long>(g_playerViewOffsetZOffset.load(std::memory_order_acquire)));
    }
    return localPlayer;
}

bool ReadInternalValue(std::uintptr_t address, void* output, SIZE_T size) {
    if (!g_process.handle || !address || !output || size == 0) return false;
    SIZE_T bytesRead = 0;
    return ReadProcessMemory(g_process.handle, reinterpret_cast<LPCVOID>(address),
        output, size, &bytesRead) != FALSE && bytesRead == size;
}

template<typename T>
bool ReadInternalValue(std::uintptr_t address, T& value) {
    return ReadInternalValue(address, &value, sizeof(T));
}

bool IsGameWindowForeground() {
    const HWND foreground = GetForegroundWindow();
    if (!foreground) return false;
    DWORD processId = 0;
    GetWindowThreadProcessId(foreground, &processId);
    return processId == GetCurrentProcessId();
}

void PulseSpaceKey() {
    INPUT input[2]{};
    input[0].type = INPUT_KEYBOARD;
    input[0].ki.wVk = VK_SPACE;
    input[0].ki.dwFlags = KEYEVENTF_KEYUP;
    input[1].type = INPUT_KEYBOARD;
    input[1].ki.wVk = VK_SPACE;
    SendInput(2, input, sizeof(INPUT));
}

float NormalizeYaw(float angle) {
    while (angle > 180.0f) angle -= 360.0f;
    while (angle < -180.0f) angle += 360.0f;
    return angle;
}

float CalculateFovRadius(int width, int height, float fov) {
    if (width <= 0 || height <= 0 || fov <= 0.0f) return 0.0f;
    if (fov >= 179.0f) return static_cast<float>(std::max(width, height));
    constexpr float radians = 0.00872664625997f;
    const float value = static_cast<float>(height) * 0.5f *
        std::tan(std::clamp(fov, 0.0f, 179.0f) * radians);
    return std::clamp(value, 0.0f, static_cast<float>(std::max(width, height)));
}

void UpdateInternalBhop(const Config& config) {
    if (!config.autoBhop || !IsGameWindowForeground() ||
        (GetAsyncKeyState(VK_SPACE) & 0x8000) == 0) {
        g_bhopWasGrounded = false;
        return;
    }
    const auto flagsOffset = g_playerFlagsOffset.load(std::memory_order_acquire);
    void* localPlayer = reinterpret_cast<void*>(g_localPlayer.load(std::memory_order_acquire));
    if (!localPlayer || flagsOffset == 0) return;
    std::int32_t flags = 0;
    if (!ReadInternalValue(reinterpret_cast<std::uintptr_t>(localPlayer) + flagsOffset, flags)) return;
    const bool grounded = (flags & 1) != 0;
    if (grounded && !g_bhopWasGrounded) PulseSpaceKey();
    g_bhopWasGrounded = grounded;
}

void UpdateInternalAim(const Config& config, const std::vector<WorldNpc>& entities) {
    if (!config.aimbotEnabled || (config.aimOnFire &&
        (GetAsyncKeyState(VK_LBUTTON) & 0x8000) == 0) || !IsGameWindowForeground() ||
        !g_gameInterfacesReady.load(std::memory_order_acquire)) return;
    const auto viewOffset = g_playerViewOffsetZOffset.load(std::memory_order_acquire);
    if (viewOffset == 0) return;
    void* localPlayer = reinterpret_cast<void*>(g_localPlayer.load(std::memory_order_acquire));
    if (!localPlayer) localPlayer = RefreshLocalPlayer();
    if (!localPlayer) return;
    InternalVector3 localOrigin{};
    float eyeOffset = 0.0f;
    if (!ReadInternalValue(reinterpret_cast<std::uintptr_t>(localPlayer) + config.originOffset, localOrigin) ||
        !ReadInternalValue(reinterpret_cast<std::uintptr_t>(localPlayer) + viewOffset, eyeOffset) ||
        !std::isfinite(eyeOffset) || std::abs(eyeOffset) > 256.0f) return;
    void* engineClient = reinterpret_cast<void*>(g_engineClient.load(std::memory_order_acquire));
    if (!IsReadableAddress(engineClient, sizeof(void*))) return;
    void** vtable = *reinterpret_cast<void***>(engineClient);
    if (!IsReadableAddress(vtable, 21 * sizeof(void*)) ||
        !IsExecutableAddress(vtable[19]) || !IsExecutableAddress(vtable[20])) return;
    auto getViewAngles = reinterpret_cast<GetViewAnglesFunction>(vtable[19]);
    auto setViewAngles = reinterpret_cast<SetViewAnglesFunction>(vtable[20]);
    float current[3]{};
    getViewAngles(engineClient, current);
    const float eyeZ = localOrigin.z + eyeOffset;
    float bestFov = config.aimFov;
    float bestPitch = 0.0f;
    float bestYaw = 0.0f;
    std::uintptr_t bestTarget = 0;
    for (const auto& entity : entities) {
        if (entity.friendly || !std::isfinite(entity.origin[0]) ||
            !std::isfinite(entity.origin[1]) || !std::isfinite(entity.origin[2])) continue;
        const float targetX = entity.origin[0] + (entity.mins[0] + entity.maxs[0]) * 0.5f;
        const float targetY = entity.origin[1] + (entity.mins[1] + entity.maxs[1]) * 0.5f;
        const float targetZ = entity.origin[2] + (config.aimTarget == 0 ?
            entity.maxs[2] * 0.9f : (entity.mins[2] + entity.maxs[2]) * 0.5f);
        const float dx = targetX - localOrigin.x;
        const float dy = targetY - localOrigin.y;
        const float dz = targetZ - eyeZ;
        const float horizontal = std::sqrt(dx * dx + dy * dy);
        if (horizontal < 1.0f) continue;
        const float pitch = -std::atan2(dz, horizontal) * 57.2957795131f;
        const float yaw = std::atan2(dy, dx) * 57.2957795131f;
        const float pitchDelta = pitch - current[0];
        const float yawDelta = NormalizeYaw(yaw - current[1]);
        const float fov = std::sqrt(pitchDelta * pitchDelta + yawDelta * yawDelta);
        if (std::isfinite(fov) && fov < bestFov) {
            bestFov = fov;
            bestPitch = pitch;
            bestYaw = yaw;
            bestTarget = entity.identity;
        }
    }
    g_aimTarget.store(bestTarget, std::memory_order_release);
    g_aimTargetFov.store(bestTarget ? bestFov : 0.0f, std::memory_order_release);
    if (!bestTarget) return;
    float nextAngles[3]{
        std::clamp(current[0] + (bestPitch - current[0]) * 0.22f, -89.0f, 89.0f),
        NormalizeYaw(current[1] + NormalizeYaw(bestYaw - current[1]) * 0.22f),
        0.0f
    };
    setViewAngles(engineClient, nextAngles);
    const auto now = std::chrono::steady_clock::now();
    if (now >= g_nextAimLog) {
        g_nextAimLog = now + std::chrono::seconds(2);
        synergylog::Write(g_module, L"SynergyInternal.log",
            "aim target=%p fov=%.2f target_mode=%s view_angles_iface=%s pitch=%.2f yaw=%.2f bone_matrix_head=unresolved target_point=collision_bounds",
            reinterpret_cast<void*>(bestTarget), bestFov, config.aimTarget == 0 ? "head_estimate" : "chest",
            g_engineInterfaceName, nextAngles[0], nextAngles[1]);
    }
}

bool PatchFactory(IDirect3D9* d3d, bool isEx, const char* source) {
    if (!IsReadableAddress(d3d, sizeof(void*))) {
        synergylog::Write(g_module, L"SynergyInternal.log",
            "factory rejected invalid object source=%s object=%p",
            source ? source : "unknown", d3d);
        return false;
    }
    void** table = *reinterpret_cast<void***>(d3d);
    if (!table || !IsReadableAddress(table, (isEx ? 21u : 17u) * sizeof(void*))) {
        synergylog::Write(g_module, L"SynergyInternal.log",
            "factory rejected invalid vtable source=%s object=%p vtable=%p ex=%u",
            source ? source : "unknown", d3d, table, isEx ? 1u : 0u);
        return false;
    }
    if (isEx) {
        g_lastExFactoryObject.store(reinterpret_cast<std::uintptr_t>(d3d), std::memory_order_release);
        g_lastExFactoryVtable.store(reinterpret_cast<std::uintptr_t>(table), std::memory_order_release);
    } else {
        g_lastFactoryObject.store(reinterpret_cast<std::uintptr_t>(d3d), std::memory_order_release);
        g_lastFactoryVtable.store(reinterpret_cast<std::uintptr_t>(table), std::memory_order_release);
    }
    wchar_t modulePath[1024]{};
    DescribeAddressModule(table, modulePath, _countof(modulePath));
    const bool createDevice = PatchVtable(d3d, 16, reinterpret_cast<void*>(&HookCreateDevice),
        reinterpret_cast<void**>(&g_originalCreateDevice));
    bool createDeviceEx = false;
    if (isEx) {
        createDeviceEx = PatchVtable(d3d, 20, reinterpret_cast<void*>(&HookCreateDeviceEx),
            reinterpret_cast<void**>(&g_originalCreateDeviceEx));
    }
    synergylog::Write(g_module, L"SynergyInternal.log",
        "factory hook source=%s object=%p vtable=%p module=%ls ex=%u CreateDevice[index=16]=%u CreateDeviceEx[index=20]=%u",
        source ? source : "unknown", d3d, table, modulePath, isEx ? 1u : 0u,
        createDevice ? 1u : 0u, createDeviceEx ? 1u : 0u);
    return isEx ? (createDevice && createDeviceEx) : createDevice;
}

bool PatchFactoryInterfaces(IDirect3D9* d3d, const char* source) {
    if (!d3d) return false;
    const bool basePatched = PatchFactory(d3d, false, source);
    IDirect3D9Ex* d3dEx = nullptr;
    const HRESULT queryStatus = d3d->QueryInterface(__uuidof(IDirect3D9Ex),
        reinterpret_cast<void**>(&d3dEx));
    if (SUCCEEDED(queryStatus) && d3dEx) {
        void** exTable = IsReadableAddress(d3dEx, sizeof(void*)) ? *reinterpret_cast<void***>(d3dEx) : nullptr;
        synergylog::Write(g_module, L"SynergyInternal.log",
            "factory QueryInterface IDirect3D9Ex source=%s result=0x%08lX object=%p vtable=%p",
            source ? source : "unknown", static_cast<unsigned long>(queryStatus), d3dEx, exTable);
        const bool exPatched = PatchFactory(d3dEx, true, "QueryInterface IDirect3D9Ex wrapper factory");
        const bool devicePatched = ProbeDeviceFromFactory(d3d, d3dEx, source);
        d3dEx->Release();
        return basePatched || exPatched || devicePatched;
    }
    synergylog::Write(g_module, L"SynergyInternal.log",
        "factory QueryInterface IDirect3D9Ex source=%s result=0x%08lX object=%p; probing base CreateDevice route",
        source ? source : "unknown", static_cast<unsigned long>(queryStatus), d3d);
    return ProbeDeviceFromFactory(d3d, nullptr, source) || basePatched;
}

IDirect3D9* WINAPI HookDirect3DCreate9(UINT sdkVersion) {
    g_activeFactoryHooks.fetch_add(1, std::memory_order_acq_rel);
    EnterHook();
    static std::atomic<unsigned long> calls{0};
    const unsigned long call = calls.fetch_add(1, std::memory_order_relaxed) + 1;
    if (call <= 5) synergylog::Write(g_module, L"SynergyInternal.log", "Direct3DCreate9 callback #%lu", call);
    const Create9Function original = g_originalCreate9 ? g_originalCreate9 : g_exportCreate9;
    IDirect3D9* result = original ? original(sdkVersion) : nullptr;
    if (result && !g_stop.load(std::memory_order_acquire)) {
        void** table = IsReadableAddress(result, sizeof(void*)) ? *reinterpret_cast<void***>(result) : nullptr;
        synergylog::Write(g_module, L"SynergyInternal.log",
            "Direct3DCreate9 callback result=%p wrapper_vtable=%p original=%p",
            result, table, reinterpret_cast<void*>(original));
        PatchFactoryInterfaces(result, "IAT Direct3DCreate9 wrapper callback");
    }
    LeaveHook();
    g_activeFactoryHooks.fetch_sub(1, std::memory_order_acq_rel);
    return result;
}

HRESULT WINAPI HookDirect3DCreate9Ex(UINT sdkVersion, IDirect3D9Ex** result) {
    g_activeFactoryHooks.fetch_add(1, std::memory_order_acq_rel);
    EnterHook();
    const unsigned long factoryCall = g_d3d9ExDetected.fetch_add(1, std::memory_order_relaxed) + 1;
    if (factoryCall <= 5) synergylog::Write(g_module, L"SynergyInternal.log",
        "Direct3DCreate9Ex callback #%lu", factoryCall);
    const Create9ExFunction original = g_originalCreate9Ex ? g_originalCreate9Ex : g_exportCreate9Ex;
    const HRESULT status = original ? original(sdkVersion, result) : D3DERR_NOTAVAILABLE;
    if (factoryCall <= 10) {
        IDirect3D9Ex* object = SUCCEEDED(status) && result ? *result : nullptr;
        void** table = IsReadableAddress(object, sizeof(void*)) ? *reinterpret_cast<void***>(object) : nullptr;
        synergylog::Write(g_module, L"SynergyInternal.log",
            "Direct3DCreate9Ex callback #%lu status=0x%08lX factory=%p vtable=%p original=%p",
            factoryCall, static_cast<unsigned long>(status), object, table, reinterpret_cast<void*>(original));
    }
    if (SUCCEEDED(status) && result && *result && !g_stop.load(std::memory_order_acquire)) {
        PatchFactory(*result, true, "IAT Direct3DCreate9Ex wrapper callback");
        ProbeDeviceFromFactory(nullptr, *result, "IAT Direct3DCreate9Ex wrapper callback");
    }
    LeaveHook();
    g_activeFactoryHooks.fetch_sub(1, std::memory_order_acq_rel);
    return status;
}

HRESULT STDMETHODCALLTYPE HookCreateDevice(IDirect3D9* d3d, UINT adapter, D3DDEVTYPE deviceType,
    HWND focusWindow, DWORD behaviorFlags, D3DPRESENT_PARAMETERS* parameters,
    IDirect3DDevice9** device) {
    g_activeFactoryHooks.fetch_add(1, std::memory_order_acq_rel);
    EnterHook();
    const unsigned long call = g_createDeviceCalls.fetch_add(1, std::memory_order_relaxed) + 1;
    const auto original = reinterpret_cast<CreateDeviceFunction>(
        OriginalForVtable(d3d, 16, reinterpret_cast<void*>(g_originalCreateDevice)));
    void** factoryTable = IsReadableAddress(d3d, sizeof(void*)) ? *reinterpret_cast<void***>(d3d) : nullptr;
    const HRESULT status = original ?
        original(d3d, adapter, deviceType, focusWindow, behaviorFlags, parameters, device) : D3DERR_NOTAVAILABLE;
    IDirect3DDevice9* created = SUCCEEDED(status) && device ? *device : nullptr;
    void** deviceTable = IsReadableAddress(created, sizeof(void*)) ? *reinterpret_cast<void***>(created) : nullptr;
    if (call <= 10) synergylog::Write(g_module, L"SynergyInternal.log",
        "CreateDevice callback #%lu factory=%p factory_vtable=%p slot=16 original=%p status=0x%08lX device=%p device_vtable=%p",
        call, d3d, factoryTable, reinterpret_cast<void*>(original),
        static_cast<unsigned long>(status), created, deviceTable);
    if (created) {
        g_deviceCreated.fetch_add(1, std::memory_order_relaxed);
        if (!g_stop.load(std::memory_order_acquire)) PatchDevice(created, false);
    }
    LeaveHook();
    g_activeFactoryHooks.fetch_sub(1, std::memory_order_acq_rel);
    return status;
}

HRESULT STDMETHODCALLTYPE HookCreateDeviceEx(IDirect3D9Ex* d3d, UINT adapter, D3DDEVTYPE deviceType,
    HWND focusWindow, DWORD behaviorFlags, D3DPRESENT_PARAMETERS* parameters,
    D3DDISPLAYMODEEX* fullscreenMode, IDirect3DDevice9Ex** device) {
    g_activeFactoryHooks.fetch_add(1, std::memory_order_acq_rel);
    EnterHook();
    g_d3d9ExDetected.store(1, std::memory_order_release);
    const unsigned long call = g_createDeviceExCalls.fetch_add(1, std::memory_order_relaxed) + 1;
    const auto original = reinterpret_cast<CreateDeviceExFunction>(
        OriginalForVtable(d3d, 20, reinterpret_cast<void*>(g_originalCreateDeviceEx)));
    void** factoryTable = IsReadableAddress(d3d, sizeof(void*)) ? *reinterpret_cast<void***>(d3d) : nullptr;
    const HRESULT status = original ?
        original(d3d, adapter, deviceType, focusWindow, behaviorFlags, parameters, fullscreenMode, device) :
        D3DERR_NOTAVAILABLE;
    IDirect3DDevice9Ex* created = SUCCEEDED(status) && device ? *device : nullptr;
    void** deviceTable = IsReadableAddress(created, sizeof(void*)) ? *reinterpret_cast<void***>(created) : nullptr;
    if (call <= 10) synergylog::Write(g_module, L"SynergyInternal.log",
        "CreateDeviceEx callback #%lu factory=%p factory_vtable=%p slot=20 original=%p status=0x%08lX device=%p device_vtable=%p",
        call, d3d, factoryTable, reinterpret_cast<void*>(original),
        static_cast<unsigned long>(status), created, deviceTable);
    if (created) {
        g_deviceCreated.fetch_add(1, std::memory_order_relaxed);
        if (!g_stop.load(std::memory_order_acquire)) PatchDevice(created, true);
    }
    LeaveHook();
    g_activeFactoryHooks.fetch_sub(1, std::memory_order_acq_rel);
    return status;
}

bool RenderAtPresent(IDirect3DDevice9* device) {
    if (g_endSceneObserved.exchange(true, std::memory_order_acq_rel)) return false;
    if (FAILED(device->BeginScene())) return false;
    const bool drew = RenderFrame(device);
    const auto original = reinterpret_cast<EndSceneFunction>(
        OriginalForVtable(device, 42, reinterpret_cast<void*>(g_originalEndScene)));
    if (original) original(device);
    else device->EndScene();
    g_frameRendered.store(drew, std::memory_order_release);
    return drew;
}

HRESULT STDMETHODCALLTYPE HookEndScene(IDirect3DDevice9* device) {
    EnterHook();
    const unsigned long callIndex = g_endSceneCalls.fetch_add(1, std::memory_order_relaxed) + 1;
    if (!g_stop.load(std::memory_order_acquire) &&
        !g_endSceneObserved.exchange(true, std::memory_order_acq_rel)) {
        g_frameRendered.store(RenderFrame(device), std::memory_order_release);
    }
    synergylog::Write(g_module, L"SynergyInternal.log",
        "EndScene callback #%lu device=%p vtable=%p markers_drawn=%lu matrix_valid=%u entities=%lu",
        callIndex, device, IsReadableAddress(device, sizeof(void*)) ? *reinterpret_cast<void***>(device) : nullptr,
        static_cast<unsigned long>(g_markersDrawn.load(std::memory_order_acquire)),
        g_matrixValid.load(std::memory_order_acquire) ? 1u : 0u,
        static_cast<unsigned long>(g_entityCount.load(std::memory_order_acquire)));
    const auto original = reinterpret_cast<EndSceneFunction>(
        OriginalForVtable(device, 42, reinterpret_cast<void*>(g_originalEndScene)));
    const HRESULT result = original ? original(device) : D3D_OK;
    LeaveHook();
    return result;
}

HRESULT STDMETHODCALLTYPE HookPresent(IDirect3DDevice9* device, const RECT* source,
    const RECT* destination, HWND overrideWindow, const RGNDATA* dirtyRegion) {
    EnterHook();
    const unsigned long callIndex = g_presentCalls.fetch_add(1, std::memory_order_relaxed) + 1;
    if (!g_stop.load(std::memory_order_acquire) && !g_endSceneObserved.load(std::memory_order_acquire)) {
        RenderAtPresent(device);
    }
    synergylog::Write(g_module, L"SynergyInternal.log",
        "Present callback #%lu device=%p vtable=%p markers_drawn=%lu matrix_valid=%u entities=%lu",
        callIndex, device, IsReadableAddress(device, sizeof(void*)) ? *reinterpret_cast<void***>(device) : nullptr,
        static_cast<unsigned long>(g_markersDrawn.load(std::memory_order_acquire)),
        g_matrixValid.load(std::memory_order_acquire) ? 1u : 0u,
        static_cast<unsigned long>(g_entityCount.load(std::memory_order_acquire)));
    const auto original = reinterpret_cast<PresentFunction>(
        OriginalForVtable(device, 17, reinterpret_cast<void*>(g_originalPresent)));
    const HRESULT result = original ? original(device, source, destination, overrideWindow, dirtyRegion) : D3DERR_INVALIDCALL;
    if (result == D3DERR_DEVICELOST || result == D3DERR_DEVICENOTRESET) {
        g_deviceLost.store(true, std::memory_order_release);
    } else if (SUCCEEDED(result)) {
        g_deviceLost.store(false, std::memory_order_release);
    }
    g_endSceneObserved.store(false, std::memory_order_release);
    g_frameRendered.store(false, std::memory_order_release);
    LeaveHook();
    return result;
}

HRESULT STDMETHODCALLTYPE HookPresentEx(IDirect3DDevice9Ex* device, const RECT* source,
    const RECT* destination, HWND overrideWindow, const RGNDATA* dirtyRegion, DWORD flags) {
    EnterHook();
    g_d3d9ExDetected.store(1, std::memory_order_release);
    const unsigned long callIndex = g_presentCalls.fetch_add(1, std::memory_order_relaxed) + 1;
    if (!g_stop.load(std::memory_order_acquire) && !g_endSceneObserved.load(std::memory_order_acquire)) {
        RenderAtPresent(device);
    }
    synergylog::Write(g_module, L"SynergyInternal.log",
        "PresentEx callback #%lu device=%p vtable=%p markers_drawn=%lu matrix_valid=%u entities=%lu",
        callIndex, device, IsReadableAddress(device, sizeof(void*)) ? *reinterpret_cast<void***>(device) : nullptr,
        static_cast<unsigned long>(g_markersDrawn.load(std::memory_order_acquire)),
        g_matrixValid.load(std::memory_order_acquire) ? 1u : 0u,
        static_cast<unsigned long>(g_entityCount.load(std::memory_order_acquire)));
    const auto original = reinterpret_cast<PresentExFunction>(
        OriginalForVtable(device, 121, reinterpret_cast<void*>(g_originalPresentEx)));
    const HRESULT result = original ?
        original(device, source, destination, overrideWindow, dirtyRegion, flags) : D3DERR_INVALIDCALL;
    if (result == D3DERR_DEVICELOST || result == D3DERR_DEVICENOTRESET) {
        g_deviceLost.store(true, std::memory_order_release);
    } else if (SUCCEEDED(result)) {
        g_deviceLost.store(false, std::memory_order_release);
    }
    g_endSceneObserved.store(false, std::memory_order_release);
    g_frameRendered.store(false, std::memory_order_release);
    LeaveHook();
    return result;
}

HRESULT STDMETHODCALLTYPE HookReset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* parameters) {
    EnterHook();
    g_resetCalls.fetch_add(1, std::memory_order_relaxed);
    const auto original = reinterpret_cast<ResetFunction>(
        OriginalForVtable(device, 16, reinterpret_cast<void*>(g_originalReset)));
    const HRESULT result = original ? original(device, parameters) : D3DERR_INVALIDCALL;
    g_deviceLost.store(FAILED(result), std::memory_order_release);
    LeaveHook();
    return result;
}

HRESULT STDMETHODCALLTYPE HookResetEx(IDirect3DDevice9Ex* device, D3DPRESENT_PARAMETERS* parameters,
    D3DDISPLAYMODEEX* mode) {
    EnterHook();
    g_resetCalls.fetch_add(1, std::memory_order_relaxed);
    const auto original = reinterpret_cast<ResetExFunction>(
        OriginalForVtable(device, 132, reinterpret_cast<void*>(g_originalResetEx)));
    const HRESULT result = original ? original(device, parameters, mode) : D3DERR_INVALIDCALL;
    g_deviceLost.store(FAILED(result), std::memory_order_release);
    LeaveHook();
    return result;
}

bool PatchModuleImports(HMODULE module, DWORD moduleSize) {
    if (!module || moduleSize < sizeof(IMAGE_DOS_HEADER) + sizeof(IMAGE_NT_HEADERS32)) return false;
    auto* base = reinterpret_cast<std::uint8_t*>(module);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (!IsReadableAddress(dos, sizeof(*dos)) || dos->e_magic != IMAGE_DOS_SIGNATURE ||
        dos->e_lfanew <= 0 || static_cast<std::uint32_t>(dos->e_lfanew) > moduleSize - sizeof(IMAGE_NT_HEADERS32)) return false;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
    if (!IsReadableAddress(nt, sizeof(*nt)) || nt->Signature != IMAGE_NT_SIGNATURE ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC) return false;
    const auto directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!directory.VirtualAddress || directory.Size < sizeof(IMAGE_IMPORT_DESCRIPTOR) ||
        directory.VirtualAddress >= moduleSize || directory.Size > moduleSize - directory.VirtualAddress) return false;

    bool found = false;
    auto* descriptors = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + directory.VirtualAddress);
    const std::size_t descriptorCount = directory.Size / sizeof(IMAGE_IMPORT_DESCRIPTOR);
    for (std::size_t index = 0; index < descriptorCount; ++index) {
        auto* descriptor = &descriptors[index];
        if (!IsReadableAddress(descriptor, sizeof(*descriptor)) || descriptor->Name == 0) break;
        if (descriptor->Name >= moduleSize ||
            !std::memchr(base + descriptor->Name, 0, moduleSize - descriptor->Name)) continue;
        const char* importedModule = reinterpret_cast<const char*>(base + descriptor->Name);
        if (_stricmp(importedModule, "d3d9.dll") != 0 ||
            descriptor->OriginalFirstThunk == 0 || descriptor->FirstThunk == 0 ||
            descriptor->OriginalFirstThunk >= moduleSize || descriptor->FirstThunk >= moduleSize) continue;

        auto* names = reinterpret_cast<IMAGE_THUNK_DATA32*>(base + descriptor->OriginalFirstThunk);
        auto* slots = reinterpret_cast<IMAGE_THUNK_DATA32*>(base + descriptor->FirstThunk);
        const std::size_t namesCount = (moduleSize - descriptor->OriginalFirstThunk) / sizeof(IMAGE_THUNK_DATA32);
        const std::size_t slotsCount = (moduleSize - descriptor->FirstThunk) / sizeof(IMAGE_THUNK_DATA32);
        const std::size_t thunkCount = std::min(namesCount, slotsCount);
        for (std::size_t thunk = 0; thunk < thunkCount; ++thunk) {
            if (!IsReadableAddress(&names[thunk], sizeof(IMAGE_THUNK_DATA32)) ||
                !IsReadableAddress(&slots[thunk], sizeof(IMAGE_THUNK_DATA32)) ||
                names[thunk].u1.AddressOfData == 0) break;
            if (IMAGE_SNAP_BY_ORDINAL32(names[thunk].u1.Ordinal)) continue;
            const DWORD nameRva = names[thunk].u1.AddressOfData;
            if (nameRva >= moduleSize || moduleSize - nameRva < sizeof(WORD) + 1) continue;
            auto* importName = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + nameRva);
            if (!IsReadableAddress(importName, sizeof(WORD) + 1)) continue;
            const char* name = reinterpret_cast<const char*>(importName->Name);
            if (!std::memchr(name, 0, moduleSize - nameRva - sizeof(WORD))) continue;
            void* replacement = nullptr;
            void** original = nullptr;
            if (std::strcmp(name, "Direct3DCreate9") == 0) {
                replacement = reinterpret_cast<void*>(&HookDirect3DCreate9);
                original = reinterpret_cast<void**>(&g_originalCreate9);
            } else if (std::strcmp(name, "Direct3DCreate9Ex") == 0) {
                replacement = reinterpret_cast<void*>(&HookDirect3DCreate9Ex);
                original = reinterpret_cast<void**>(&g_originalCreate9Ex);
            }
            if (!replacement) continue;
            auto** slot = reinterpret_cast<void**>(&slots[thunk].u1.Function);
            const bool isCreate9 = std::strcmp(name, "Direct3DCreate9") == 0;
            const void* exportAddress = isCreate9 ?
                reinterpret_cast<const void*>(g_exportCreate9) :
                reinterpret_cast<const void*>(g_exportCreate9Ex);
            void* previousValue = *slot;
            if (PatchSlot(slot, replacement, original, g_importPatches, name, exportAddress)) {
                found = true;
                if (isCreate9) {
                    g_create9IatHooks.fetch_add(1, std::memory_order_relaxed);
                    const auto route = reinterpret_cast<Create9Function>(previousValue);
                    if (route && route != g_exportCreate9 &&
                        std::find(g_create9Routes.begin(), g_create9Routes.end(), route) == g_create9Routes.end())
                        g_create9Routes.push_back(route);
                } else {
                    g_create9ExIatHooks.fetch_add(1, std::memory_order_relaxed);
                    const auto route = reinterpret_cast<Create9ExFunction>(previousValue);
                    if (route && route != g_exportCreate9Ex &&
                        std::find(g_create9ExRoutes.begin(), g_create9ExRoutes.end(), route) == g_create9ExRoutes.end())
                        g_create9ExRoutes.push_back(route);
                }
                synergylog::Write(g_module, L"SynergyInternal.log",
                    "IAT factory route module=%p function=%s export=%p slot=%p original=%p previous=%p replacement=%p",
                    module, name, exportAddress, slot, original ? *original : previousValue,
                    previousValue, replacement);
            }
        }
    }
    return found;
}

bool IsTargetImportModule(const wchar_t* name) {
    return _wcsicmp(name, L"SynergyInternal.dll") != 0 &&
        _wcsicmp(name, L"d3d9.dll") != 0;
}

bool InstallFactoryHooks() {
    g_d3d9Module = LoadLibraryW(L"d3d9.dll");
    if (!g_d3d9Module) {
        g_lastError.store(1, std::memory_order_release);
        synergylog::Write(g_module, L"SynergyInternal.log", "LoadLibraryW d3d9.dll failed error=%lu", GetLastError());
        return false;
    }

    std::uintptr_t d3dBase = 0;
    std::uint32_t d3dSize = 0;
    GetImageRange(g_d3d9Module, d3dBase, d3dSize);
    synergylog::Write(g_module, L"SynergyInternal.log",
        "d3d9.dll base=0x%08lX size=0x%08lX",
        static_cast<unsigned long>(d3dBase), static_cast<unsigned long>(d3dSize));

    g_exportCreate9 = reinterpret_cast<Create9Function>(GetProcAddress(g_d3d9Module, "Direct3DCreate9"));
    g_exportCreate9Ex = reinterpret_cast<Create9ExFunction>(GetProcAddress(g_d3d9Module, "Direct3DCreate9Ex"));
    const bool create9Executable = IsExecutableAddress(reinterpret_cast<void*>(g_exportCreate9));
    const bool create9ExExecutable = IsExecutableAddress(reinterpret_cast<void*>(g_exportCreate9Ex));
    synergylog::Write(g_module, L"SynergyInternal.log",
        "d3d9 export Direct3DCreate9 address=%p executable=%u; Direct3DCreate9Ex address=%p executable=%u",
        reinterpret_cast<void*>(g_exportCreate9), create9Executable ? 1u : 0u,
        reinterpret_cast<void*>(g_exportCreate9Ex), create9ExExecutable ? 1u : 0u);

    bool factoryHooked = false;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, GetCurrentProcessId());
    if (snapshot != INVALID_HANDLE_VALUE) {
        MODULEENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        if (Module32FirstW(snapshot, &entry)) {
            do {
                if (IsTargetImportModule(entry.szModule) &&
                    PatchModuleImports(entry.hModule, entry.modBaseSize)) {
                    factoryHooked = true;
                }
            } while (Module32NextW(snapshot, &entry));
        }
        CloseHandle(snapshot);
    } else {
        synergylog::Write(g_module, L"SynergyInternal.log", "Module snapshot failed error=%lu", GetLastError());
    }

    if (g_exportCreate9) {
        IDirect3D9* d3d = g_exportCreate9(D3D_SDK_VERSION);
        if (d3d) {
            factoryHooked = PatchFactoryInterfaces(d3d, "d3d9.dll Direct3DCreate9 export probe") || factoryHooked;
            d3d->Release();
        } else {
            synergylog::Write(g_module, L"SynergyInternal.log", "Direct3DCreate9 export probe returned null");
        }
    }

    if (g_exportCreate9Ex) {
        IDirect3D9Ex* d3dEx = nullptr;
        const HRESULT result = g_exportCreate9Ex(D3D_SDK_VERSION, &d3dEx);
        if (SUCCEEDED(result) && d3dEx) {
            factoryHooked = PatchFactory(d3dEx, true, "d3d9.dll Direct3DCreate9Ex export probe") || factoryHooked;
            factoryHooked = ProbeDeviceFromFactory(nullptr, d3dEx, "d3d9.dll Direct3DCreate9Ex export probe") || factoryHooked;
            d3dEx->Release();
        } else {
            synergylog::Write(g_module, L"SynergyInternal.log",
                "Direct3DCreate9Ex export probe failed result=0x%08lX", static_cast<unsigned long>(result));
        }
    }

    for (std::size_t index = 0; index < g_create9Routes.size(); ++index) {
        IDirect3D9* wrapperFactory = g_create9Routes[index](D3D_SDK_VERSION);
        if (!wrapperFactory) continue;
        synergylog::Write(g_module, L"SynergyInternal.log",
            "late factory route probe Direct3DCreate9 index=%llu route=%p factory=%p vtable=%p",
            static_cast<unsigned long long>(index), reinterpret_cast<void*>(g_create9Routes[index]),
            wrapperFactory, IsReadableAddress(wrapperFactory, sizeof(void*)) ? *reinterpret_cast<void***>(wrapperFactory) : nullptr);
        factoryHooked = PatchFactoryInterfaces(wrapperFactory, "late IAT Direct3DCreate9 route") || factoryHooked;
        wrapperFactory->Release();
    }
    for (std::size_t index = 0; index < g_create9ExRoutes.size(); ++index) {
        IDirect3D9Ex* wrapperFactory = nullptr;
        const HRESULT status = g_create9ExRoutes[index](D3D_SDK_VERSION, &wrapperFactory);
        if (!SUCCEEDED(status) || !wrapperFactory) continue;
        synergylog::Write(g_module, L"SynergyInternal.log",
            "late factory route probe Direct3DCreate9Ex index=%llu route=%p status=0x%08lX factory=%p vtable=%p",
            static_cast<unsigned long long>(index), reinterpret_cast<void*>(g_create9ExRoutes[index]),
            static_cast<unsigned long>(status), wrapperFactory,
            IsReadableAddress(wrapperFactory, sizeof(void*)) ? *reinterpret_cast<void***>(wrapperFactory) : nullptr);
        PatchFactory(wrapperFactory, true, "late IAT Direct3DCreate9Ex route");
        factoryHooked = ProbeDeviceFromFactory(nullptr, wrapperFactory, "late IAT Direct3DCreate9Ex route") || factoryHooked;
        wrapperFactory->Release();
    }

    synergylog::Write(g_module, L"SynergyInternal.log",
        "factory scan summary imports_patched=%llu Direct3DCreate9_IAT=%lu Direct3DCreate9Ex_IAT=%lu export9=%u export9Ex=%u last_factory=%p last_factory_vtable=%p last_ex_factory=%p last_ex_vtable=%p CreateDevice_calls=%lu CreateDeviceEx_calls=%lu",
        static_cast<unsigned long long>(g_importPatches.size()),
        static_cast<unsigned long>(g_create9IatHooks.load(std::memory_order_acquire)),
        static_cast<unsigned long>(g_create9ExIatHooks.load(std::memory_order_acquire)),
        g_exportCreate9 ? 1u : 0u, g_exportCreate9Ex ? 1u : 0u,
        reinterpret_cast<void*>(g_lastFactoryObject.load(std::memory_order_acquire)),
        reinterpret_cast<void*>(g_lastFactoryVtable.load(std::memory_order_acquire)),
        reinterpret_cast<void*>(g_lastExFactoryObject.load(std::memory_order_acquire)),
        reinterpret_cast<void*>(g_lastExFactoryVtable.load(std::memory_order_acquire)),
        static_cast<unsigned long>(g_createDeviceCalls.load(std::memory_order_acquire)),
        static_cast<unsigned long>(g_createDeviceExCalls.load(std::memory_order_acquire)));
    if (g_exportCreate9Ex && g_create9ExIatHooks.load(std::memory_order_acquire) == 0) {
        synergylog::Write(g_module, L"SynergyInternal.log",
            "Direct3DCreate9Ex IAT is absent; direct export probe object=%p vtable=%p, Direct3DCreate9 wrapper callbacks query IDirect3D9Ex and patch the returned wrapper CreateDeviceEx slot",
            reinterpret_cast<void*>(g_lastExFactoryObject.load(std::memory_order_acquire)),
            reinterpret_cast<void*>(g_lastExFactoryVtable.load(std::memory_order_acquire)));
    }

    if (!factoryHooked) {
        g_lastError.store(2, std::memory_order_release);
        synergylog::Write(g_module, L"SynergyInternal.log", "No D3D9 factory or import hooks installed");
        return false;
    }
    if (!g_hookedPresent.load(std::memory_order_acquire) &&
        !g_hookedPresentEx.load(std::memory_order_acquire) &&
        !g_hookedEndScene.load(std::memory_order_acquire)) {
        g_lastError.store(4, std::memory_order_release);
        synergylog::Write(g_module, L"SynergyInternal.log",
            "device callback hooks were not installed on any probed vtable class; Present/PresentEx/EndScene will not be observed until a usable wrapper device vtable is found");
    }

    g_hookInstalled.store(true, std::memory_order_release);
    g_lastError.store(3, std::memory_order_release);
    synergylog::Write(g_module, L"SynergyInternal.log",
        "Factory hooks installed; probed_device_vtable_classes=%llu hooked_present=%u hooked_endscene=%u hooked_presentex=%u device_vtable=%p",
        static_cast<unsigned long long>(g_probedFactoryVtables.size()),
        g_hookedPresent.load(std::memory_order_acquire) ? 1u : 0u,
        g_hookedEndScene.load(std::memory_order_acquire) ? 1u : 0u,
        g_hookedPresentEx.load(std::memory_order_acquire) ? 1u : 0u,
        reinterpret_cast<void*>(g_deviceVtable.load(std::memory_order_acquire)));
    return true;
}

bool RestorePatches(std::vector<ImportPatch>& patches) {
    bool success = true;
    std::lock_guard<std::mutex> lock(g_patchMutex);
    for (auto iterator = patches.rbegin(); iterator != patches.rend(); ++iterator) {
        if (!iterator->slot) continue;
        DWORD previousProtection = 0;
        if (!VirtualProtect(iterator->slot, sizeof(void*), PAGE_EXECUTE_READWRITE, &previousProtection)) {
            success = false;
            continue;
        }
        if (*iterator->slot == iterator->replacement) {
            InterlockedExchangePointer(reinterpret_cast<void* volatile*>(iterator->slot), iterator->original);
        }
        DWORD ignored = 0;
        const BOOL restored = VirtualProtect(iterator->slot, sizeof(void*), previousProtection, &ignored);
        if (!restored) success = false;
        synergylog::Write(g_module, L"SynergyInternal.log",
            "hook restored slot=%p old=%p replacement=%p protection_restored=%u error=%lu",
            iterator->slot, iterator->original, iterator->replacement,
            restored ? 1u : 0u, restored ? 0ul : GetLastError());
    }
    if (success) patches.clear();
    return success;
}

bool RemoveHooks() {
    synergylog::Write(g_module, L"SynergyInternal.log",
        "RemoveHooks begin imports=%llu vtables=%llu",
        static_cast<unsigned long long>(g_importPatches.size()),
        static_cast<unsigned long long>(g_vtablePatches.size()));
    if (!RestorePatches(g_importPatches)) {
        g_lastError.store(90, std::memory_order_release);
        return false;
    }

    for (int attempt = 0; attempt < 5000 &&
        g_activeFactoryHooks.load(std::memory_order_acquire) != 0; ++attempt) Sleep(1);
    if (g_activeFactoryHooks.load(std::memory_order_acquire) != 0) {
        g_lastError.store(91, std::memory_order_release);
        return false;
    }

    if (!RestorePatches(g_vtablePatches)) {
        g_lastError.store(90, std::memory_order_release);
        return false;
    }

    for (int attempt = 0; attempt < 5000 &&
        g_activeHooks.load(std::memory_order_acquire) != 0; ++attempt) Sleep(1);
    if (g_activeHooks.load(std::memory_order_acquire) != 0) {
        g_lastError.store(92, std::memory_order_release);
        return false;
    }

    g_hookInstalled.store(false, std::memory_order_release);
    synergylog::Write(g_module, L"SynergyInternal.log", "RemoveHooks complete");
    if (g_d3d9Module) {
        FreeLibrary(g_d3d9Module);
        g_d3d9Module = nullptr;
    }
    return true;
}


void InternalWorker() {
    if (!g_modulesInitialized.load(std::memory_order_acquire) || !g_sharedSettings ||
        !g_diagnosticsBlock || !IsInternalDiagnosticsLayoutValid(g_diagnosticsBlock, g_diagnosticsMappedSize)) {
        synergylog::Write(g_module, L"SynergyInternal.log",
            "InternalWorker not started: initialization incomplete modules_ready=%u settings=%p settings_size=%llu diagnostics=%p diagnostics_size=%llu",
            g_modulesInitialized.load(std::memory_order_acquire) ? 1u : 0u,
            g_sharedSettings, static_cast<unsigned long long>(g_sharedSettingsMappedSize),
            g_diagnosticsBlock, static_cast<unsigned long long>(g_diagnosticsMappedSize));
        return;
    }
    synergylog::Write(g_module, L"SynergyInternal.log",
        "InternalWorker started modules_initialized=1 settings=%p settings_size=%llu diagnostics=%p diagnostics_size=%llu",
        g_sharedSettings, static_cast<unsigned long long>(g_sharedSettingsMappedSize),
        g_diagnosticsBlock, static_cast<unsigned long long>(g_diagnosticsMappedSize));
    Config config;
    g_configPath = (std::filesystem::path(ModuleDirectory()) / L"config.json").wstring();
    const bool configLoaded = LoadConfig(g_configPath, config);
    if (!configLoaded || !OffsetsConfigured(config)) {
        g_lastError.store(10, std::memory_order_release);
        synergylog::Write(g_module, L"SynergyInternal.log",
            "config invalid path=%ls loaded=%u offsets_valid=%u",
            g_configPath.c_str(), configLoaded ? 1u : 0u,
            configLoaded && OffsetsConfigured(config) ? 1u : 0u);
        return;
    }
    synergylog::Write(g_module, L"SynergyInternal.log",
        "config path=%ls viewRootRva=0x%08lX checkOffset=0x%08lX expectedMethod=0x%08lX count=0x%08lX array=0x%08lX matrix=0x%08lX",
        g_configPath.c_str(), static_cast<unsigned long>(config.engineViewRootRva),
        static_cast<unsigned long>(config.viewRootVtableCheckOffset),
        static_cast<unsigned long>(config.viewRootExpectedMethodRva),
        static_cast<unsigned long>(config.viewCountOffset),
        static_cast<unsigned long>(config.viewArrayPointerOffset),
        static_cast<unsigned long>(config.viewSingleMatrixOffset));
    g_engineViewRootRva.store(static_cast<std::uint32_t>(config.engineViewRootRva), std::memory_order_release);
    g_viewRootCheckOffset.store(static_cast<std::uint32_t>(config.viewRootVtableCheckOffset), std::memory_order_release);
    g_viewRootExpectedMethodRva.store(static_cast<std::uint32_t>(config.viewRootExpectedMethodRva), std::memory_order_release);
    g_viewCountOffset.store(static_cast<std::uint32_t>(config.viewCountOffset), std::memory_order_release);
    g_viewArrayPointerOffset.store(static_cast<std::uint32_t>(config.viewArrayPointerOffset), std::memory_order_release);
    g_viewSingleMatrixOffset.store(static_cast<std::uint32_t>(config.viewSingleMatrixOffset), std::memory_order_release);

    auto nextAttach = std::chrono::steady_clock::time_point{};
    auto nextScan = std::chrono::steady_clock::time_point{};
    auto nextDeviceCallbackLog = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    bool deviceCallbackObserved = false;
    auto cached = std::make_shared<const std::vector<CachedNpc>>();
    g_cachedEntities.store(cached, std::memory_order_release);
    ScanStats scanStats{};

    while (!g_stop.load(std::memory_order_acquire)) {
        const auto now = std::chrono::steady_clock::now();

        config.maxDistance = static_cast<float>(ReadSharedSetting(
            &g_sharedSettings->maxDistance, static_cast<LONG>(config.maxDistance), "maxDistance"));
        config.showFriendlyNpc = ReadSharedSetting(
            &g_sharedSettings->showFriendly, config.showFriendlyNpc ? 1 : 0, "showFriendly") != 0;
        config.boxStyle = ReadSharedSetting(
            &g_sharedSettings->boxStyle, static_cast<LONG>(config.boxStyle), "boxStyle");
        config.internalVisible = ReadSharedSetting(
            &g_sharedSettings->internalVisible, config.internalVisible ? 1 : 0, "internalVisible") != 0;
        config.autoBhop = ReadSharedSetting(&g_sharedSettings->autoBhop, config.autoBhop ? 1 : 0, "autoBhop") != 0;
        config.aimbotEnabled = ReadSharedSetting(&g_sharedSettings->aimbotEnabled, config.aimbotEnabled ? 1 : 0, "aimbotEnabled") != 0;
        config.aimFov = std::clamp(static_cast<float>(ReadSharedSetting(
            &g_sharedSettings->aimFov, static_cast<LONG>(std::lround(config.aimFov)), "aimFov")), 0.0f, 180.0f);
        config.showFovCircle = ReadSharedSetting(
            &g_sharedSettings->showFovCircle, config.showFovCircle ? 1 : 0, "showFovCircle") != 0;
        config.aimTarget = std::clamp(static_cast<std::int32_t>(ReadSharedSetting(
            &g_sharedSettings->aimTarget, config.aimTarget, "aimTarget")), 0, 1);
        config.aimOnFire = ReadSharedSetting(
            &g_sharedSettings->aimOnFire, config.aimOnFire ? 1 : 0, "aimOnFire") != 0;
        g_visible.store(config.internalVisible, std::memory_order_release);

        if (!g_process.handle) {
            if (now >= nextAttach) {
                if (AttachCurrentProcess(g_process, config)) {
                    synergylog::Write(g_module, L"SynergyInternal.log",
                        "AttachCurrentProcess success pid=%lu pointer_bits=%u clientBase=0x%08lX clientSize=0x%08lX engineBase=0x%08lX engineSize=0x%08lX hwnd=%p",
                        GetCurrentProcessId(), g_process.targetPointerSize * 8,
                        static_cast<unsigned long>(g_process.clientBase), g_process.clientSize,
                        static_cast<unsigned long>(g_process.engineBase), g_process.engineSize,
                        g_process.gameWindow);
                    g_clientBaseDiagnostic.store(static_cast<std::uint32_t>(g_process.clientBase), std::memory_order_release);
                    g_engineBaseDiagnostic.store(static_cast<std::uint32_t>(g_process.engineBase), std::memory_order_release);
                    InitializeSourceInterfaces();
                    RefreshLocalPlayer();
                    nextScan = std::chrono::steady_clock::time_point{};
                    g_lastError.store(0, std::memory_order_release);
                } else {
                    const unsigned long previous = static_cast<unsigned long>(g_lastError.exchange(11, std::memory_order_acq_rel));
                    if (previous != 11) synergylog::Write(g_module, L"SynergyInternal.log",
                        "AttachCurrentProcess failed; retry scheduled in 1000ms");
                }
                nextAttach = now + std::chrono::milliseconds(1000);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }

        if (now >= g_nextLocalPlayerUpdate) {
            if (!g_gameInterfacesReady.load(std::memory_order_acquire)) InitializeSourceInterfaces();
            if (g_gameInterfacesReady.load(std::memory_order_acquire) &&
                (g_localPlayer.load(std::memory_order_acquire) == 0 || now >= g_nextLocalPlayerUpdate))
                RefreshLocalPlayer();
            g_nextLocalPlayerUpdate = now + std::chrono::milliseconds(250);
        }
        UpdateInternalBhop(config);

        if (now >= nextDeviceCallbackLog) {
            const auto presentCount = g_presentCalls.load(std::memory_order_acquire);
            const auto endSceneCount = g_endSceneCalls.load(std::memory_order_acquire);
            if (presentCount != 0 || endSceneCount != 0) {
                if (!deviceCallbackObserved) {
                    deviceCallbackObserved = true;
                    synergylog::Write(g_module, L"SynergyInternal.log",
                        "game D3D callbacks observed present_calls=%lu endscene_calls=%lu device_vtable=%p markers_drawn=%lu",
                        static_cast<unsigned long>(presentCount), static_cast<unsigned long>(endSceneCount),
                        reinterpret_cast<void*>(g_deviceVtable.load(std::memory_order_acquire)),
                        static_cast<unsigned long>(g_markersDrawn.load(std::memory_order_acquire)));
                }
            } else {
                synergylog::Write(g_module, L"SynergyInternal.log",
                    "no game Present/PresentEx/EndScene callbacks observed hooked_present=%u hooked_presentex=%u hooked_endscene=%u probe_device_vtable=%p; game device may use a different wrapper vtable",
                    g_hookedPresent.load(std::memory_order_acquire) ? 1u : 0u,
                    g_hookedPresentEx.load(std::memory_order_acquire) ? 1u : 0u,
                    g_hookedEndScene.load(std::memory_order_acquire) ? 1u : 0u,
                    reinterpret_cast<void*>(g_deviceVtable.load(std::memory_order_acquire)));
            }
            nextDeviceCallbackLog = now + std::chrono::seconds(5);
        }

        if (now >= nextScan) {
            g_scanComplete.store(false, std::memory_order_release);
            ScanStats freshStats{};
            const auto scanStart = std::chrono::steady_clock::now();
            auto freshCache = ScanNpcEntities(g_process, config, config.showFriendlyNpc, freshStats);
            const auto scanEnd = std::chrono::steady_clock::now();
            if (freshStats.scanComplete) {
                static std::int32_t previousClasses = -1;
                static std::int32_t previousHealth = -1;
                static std::int32_t previousArmor = -1;
                g_playerFlagsOffset.store(static_cast<std::uintptr_t>(freshStats.playerFlagsOffset), std::memory_order_release);
                g_playerViewOffsetZOffset.store(static_cast<std::uintptr_t>(freshStats.playerViewOffsetZOffset), std::memory_order_release);
                if (freshStats.clientClasses != previousClasses ||
                    freshStats.netvarHealth != previousHealth || freshStats.netvarArmor != previousArmor) {
                    synergylog::Write(g_module, L"SynergyInternal.log",
                        "ClientClass/RecvTable scan classes=%d health_netvars=%d armor_netvars=%d m_fFlags=0x%llX view_offset_z=0x%llX entities=%d slots=%d",
                        freshStats.clientClasses, freshStats.netvarHealth, freshStats.netvarArmor,
                        static_cast<unsigned long long>(freshStats.playerFlagsOffset),
                        static_cast<unsigned long long>(freshStats.playerViewOffsetZOffset),
                        freshStats.validEntities, freshStats.slotsRead);
                    previousClasses = freshStats.clientClasses;
                    previousHealth = freshStats.netvarHealth;
                    previousArmor = freshStats.netvarArmor;
                }
                g_cachedEntities.store(
                    std::make_shared<const std::vector<CachedNpc>>(std::move(freshCache)),
                    std::memory_order_release);
                scanStats = freshStats;
                g_scanComplete.store(true, std::memory_order_release);
            } else {
                g_lastError.store(20, std::memory_order_release);
            }
            nextScan = now + std::chrono::milliseconds(500);
            const double scanDuration = std::chrono::duration<double, std::milli>(scanEnd - scanStart).count();
            if (scanDuration > 2.0) synergylog::Write(g_module, L"SynergyInternal.log",
                "SPIKE operation=full_scan duration_ms=%.3f complete=%u",
                scanDuration, freshStats.scanComplete ? 1u : 0u);
        }

        float matrix[16]{};
        MatrixDiagnostics matrixDiagnostics{};
        const auto matrixStart = std::chrono::steady_clock::now();
        const bool matrixValid = ReadWorldToScreenMatrix(g_process, config, matrix, &matrixDiagnostics);
        const auto matrixEnd = std::chrono::steady_clock::now();
        g_matrixAddress.store(static_cast<std::uint32_t>(matrixDiagnostics.matrixAddress), std::memory_order_release);
        g_matrixRva.store(matrixDiagnostics.matrixAddress >= g_process.engineBase ?
            static_cast<std::uint32_t>(matrixDiagnostics.matrixAddress - g_process.engineBase) : 0,
            std::memory_order_release);
        g_matrixFailureStage.store(static_cast<std::uint32_t>(matrixDiagnostics.failureStage), std::memory_order_release);
        g_matrixValid.store(matrixValid, std::memory_order_release);

        const unsigned long matrixError = matrixValid ? 0ul :
            100ul + static_cast<unsigned long>(matrixDiagnostics.failureStage);
        static int previousMatrixState = -1;
        static unsigned long previousMatrixError = 0xFFFFFFFFul;
        const int matrixState = matrixValid ? 1 : 0;
        if (matrixState != previousMatrixState || matrixError != previousMatrixError) {
            synergylog::Write(g_module, L"SynergyInternal.log",
                "matrix state valid=%u address=0x%08lX rva=0x%08lX failure_stage=%d error=%lu",
                matrixValid ? 1u : 0u, static_cast<unsigned long>(matrixDiagnostics.matrixAddress),
                static_cast<unsigned long>(matrixDiagnostics.matrixAddress >= g_process.engineBase ?
                    matrixDiagnostics.matrixAddress - g_process.engineBase : 0),
                matrixDiagnostics.failureStage, matrixError);
            previousMatrixState = matrixState;
            previousMatrixError = matrixError;
        }
        if (matrixValid) {
            if (g_lastError.load(std::memory_order_acquire) >= 100)
                g_lastError.store(0, std::memory_order_release);
        } else {
            g_lastError.store(matrixError, std::memory_order_release);
        }

        auto frame = std::make_shared<InternalFrame>();
        frame->style = config.boxStyle == 0 ? BoxStyle::TwoD : BoxStyle::ThreeD;
        if (matrixValid && g_process.gameWindow && IsWindow(g_process.gameWindow)) {
            RECT client{};
            if (GetClientRect(g_process.gameWindow, &client)) {
                frame->width = client.right - client.left;
                frame->height = client.bottom - client.top;
                frame->showFovCircle = config.showFovCircle;
                frame->fovRadius = CalculateFovRadius(frame->width, frame->height, config.aimFov);
                const auto activeCache = g_cachedEntities.load(std::memory_order_acquire);
                if (activeCache && !activeCache->empty()) {
                    ScanStats liveStats = scanStats;
                    const auto snapshots = ReadCachedNpcSnapshots(g_process, config, *activeCache, liveStats);
                    g_entityCount.store(static_cast<std::uint32_t>(liveStats.validEntities), std::memory_order_release);
                    UpdateInternalAim(config, snapshots);
                    frame->markers = ProjectNpcMarkers(snapshots, matrix,
                        client.right - client.left, client.bottom - client.top, config.maxDistance);
                } else {
                    g_entityCount.store(0, std::memory_order_release);
                }
            } else {
                g_lastError.store(30, std::memory_order_release);
            }
        } else if (matrixValid && !g_process.gameWindow) {
            g_lastError.store(31, std::memory_order_release);
        }
        if (!config.showFovCircle) {
            frame->showFovCircle = false;
            frame->fovRadius = 0.0f;
        }

        g_frame.store(std::move(frame), std::memory_order_release);
        const double matrixDuration = std::chrono::duration<double, std::milli>(matrixEnd - matrixStart).count();
        if (matrixDuration > 2.0) synergylog::Write(g_module, L"SynergyInternal.log",
            "SPIKE operation=matrix_read duration_ms=%.3f", matrixDuration);
        PublishDiagnosticsSnapshot();
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }

    CloseProcess(g_process);
    synergylog::Write(g_module, L"SynergyInternal.log", "InternalWorker stopped");
}

DWORD WINAPI InitializeThread(LPVOID) {
    synergylog::Write(g_module, L"SynergyInternal.log", "Initialization thread started");
    try {
        if (!AttachDiagnosticsMapping()) {
            g_lastError.store(96, std::memory_order_release);
            g_ready.store(false, std::memory_order_release);
            synergylog::Write(g_module, L"SynergyInternal.log",
                "Initialization aborted: diagnostics mapping invalid; no hooks or workers will start");
            RemoveExceptionFilter();
            FreeLibraryAndExitThread(g_module, 0);
            return 0;
        }
        if (!AttachSharedSettingsMapping()) {
            g_lastError.store(97, std::memory_order_release);
            g_ready.store(false, std::memory_order_release);
            synergylog::Write(g_module, L"SynergyInternal.log",
                "Initialization aborted: writable shared settings mapping unavailable; no hooks or workers will start");
            CloseDiagnosticsMapping();
            RemoveExceptionFilter();
            FreeLibraryAndExitThread(g_module, 0);
            return 0;
        }
        LogTargetModules();
        g_modulesInitialized.store(true, std::memory_order_release);
        const bool hooksInstalled = InstallFactoryHooks();
        if (!hooksInstalled) {
            g_ready.store(false, std::memory_order_release);
            synergylog::Write(g_module, L"SynergyInternal.log", "Initialization failed: factory hooks unavailable");
            const bool removed = RemoveHooks();
            synergylog::Write(g_module, L"SynergyInternal.log", "Initialization cleanup removed_hooks=%u",
                removed ? 1u : 0u);
            if (removed) {
                CloseSharedSettingsMapping();
                CloseDiagnosticsMapping();
                RemoveExceptionFilter();
                FreeLibraryAndExitThread(g_module, 0);
            }
            return 0;
        }
        g_ready.store(true, std::memory_order_release);
        g_worker = std::thread(InternalWorker);
        synergylog::Write(g_module, L"SynergyInternal.log", "Initialization thread completed");
        return 1;
    } catch (...) {
        g_lastError.store(95, std::memory_order_release);
        g_ready.store(false, std::memory_order_release);
        synergylog::Write(g_module, L"SynergyInternal.log", "Initialization thread caught C++ exception");
        const bool removed = RemoveHooks();
        if (removed) {
            CloseSharedSettingsMapping();
            CloseDiagnosticsMapping();
            RemoveExceptionFilter();
            FreeLibraryAndExitThread(g_module, 0);
        }
        return 0;
    }
}

bool StopInternal() {
    synergylog::Write(g_module, L"SynergyInternal.log", "Unload requested");
    g_stop.store(true, std::memory_order_release);
    if (g_worker.joinable()) g_worker.join();
    CloseSharedSettingsMapping();
    const bool hooksRemoved = RemoveHooks();
    g_frame.store(std::shared_ptr<const InternalFrame>{}, std::memory_order_release);
    g_ready.store(false, std::memory_order_release);
    if (hooksRemoved) {
        CloseDiagnosticsMapping();
        RemoveExceptionFilter();
    }
    synergylog::Write(g_module, L"SynergyInternal.log", "Unload completed hooks_removed=%u",
        hooksRemoved ? 1u : 0u);
    return hooksRemoved;
}
}

extern "C" __declspec(dllexport) DWORD WINAPI SynergyInternalStop(LPVOID) {
    return StopInternal() ? 1 : 0;
}

extern "C" __declspec(dllexport) DWORD WINAPI SynergyInternalReady(LPVOID) {
    return g_ready.load(std::memory_order_acquire) && g_hookInstalled.load(std::memory_order_acquire) &&
        (g_presentCalls.load(std::memory_order_acquire) != 0 ||
            g_endSceneCalls.load(std::memory_order_acquire) != 0) ? 1 : 0;
}

extern "C" __declspec(dllexport) DWORD WINAPI SynergyInternalStart(LPVOID) {
    if (!g_module) return 0;
    bool expected = false;
    if (!g_startRequested.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) return 1;
    g_stop.store(false, std::memory_order_release);
    InstallExceptionFilter();
    synergylog::Write(g_module, L"SynergyInternal.log", "SynergyInternalStart called after DllMain returned");
    HANDLE thread = CreateThread(nullptr, 0, InitializeThread, nullptr, 0, nullptr);
    if (!thread) {
        const DWORD error = GetLastError();
        g_startRequested.store(false, std::memory_order_release);
        synergylog::Write(g_module, L"SynergyInternal.log", "CreateThread initialization failed error=%lu", error);
        return 0;
    }
    CloseHandle(thread);
    synergylog::Write(g_module, L"SynergyInternal.log", "Initialization thread queued");
    return 1;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = instance;
        DisableThreadLibraryCalls(instance);
    } else if (reason == DLL_PROCESS_DETACH) {
        g_stop.store(true, std::memory_order_release);
    }
    return TRUE;
}
