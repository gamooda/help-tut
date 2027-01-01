#include "config.hpp"
#include "process.hpp"
#include "overlay.hpp"
#include "internal_api.hpp"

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
std::atomic_ulong g_d3d9ExDetected{0};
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
std::atomic<std::shared_ptr<const InternalFrame>> g_frame;
std::atomic<std::shared_ptr<const std::vector<CachedNpc>>> g_cachedEntities;
std::thread g_worker;
std::wstring g_configPath;
ProcessState g_process;
InternalSharedSettings* g_sharedSettings = nullptr;
HANDLE g_sharedSettingsMapping = nullptr;
std::vector<ImportPatch> g_importPatches;
std::vector<ImportPatch> g_vtablePatches;
std::mutex g_patchMutex;
Create9Function g_originalCreate9 = nullptr;
Create9ExFunction g_originalCreate9Ex = nullptr;
CreateDeviceFunction g_originalCreateDevice = nullptr;
CreateDeviceExFunction g_originalCreateDeviceEx = nullptr;
PresentFunction g_originalPresent = nullptr;
PresentExFunction g_originalPresentEx = nullptr;
EndSceneFunction g_originalEndScene = nullptr;
ResetFunction g_originalReset = nullptr;
ResetExFunction g_originalResetEx = nullptr;
InternalDiagnostics g_diagnostics{};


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
    if (!frame || frame->markers.empty()) return false;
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

bool PatchSlot(void** slot, void* replacement, void** original, std::vector<ImportPatch>& collection) {
    if (!slot || !replacement) return false;
    std::lock_guard<std::mutex> lock(g_patchMutex);
    const auto existing = std::find_if(collection.begin(), collection.end(),
        [&](const ImportPatch& item) { return item.slot == slot; });
    if (existing != collection.end()) return *slot == replacement;

    void* current = *slot;
    if (current == replacement) return true;
    DWORD previousProtection = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_EXECUTE_READWRITE, &previousProtection)) return false;
    if (original && !*original) *original = current;
    InterlockedExchangePointer(reinterpret_cast<void* volatile*>(slot), replacement);
    DWORD ignored = 0;
    VirtualProtect(slot, sizeof(void*), previousProtection, &ignored);
    collection.push_back({slot, current, replacement});
    return true;
}

bool PatchVtable(void* object, std::size_t index, void* replacement, void** original) {
    if (!object) return false;
    void** table = *reinterpret_cast<void***>(object);
    if (!table) return false;
    return PatchSlot(&table[index], replacement, original, g_vtablePatches);
}

bool PatchDevice(IDirect3DDevice9* device, bool isEx) {
    if (!device) return false;
    const bool presentHooked = PatchVtable(device, 17, reinterpret_cast<void*>(&HookPresent),
        reinterpret_cast<void**>(&g_originalPresent));
    const bool endSceneHooked = PatchVtable(device, 42, reinterpret_cast<void*>(&HookEndScene),
        reinterpret_cast<void**>(&g_originalEndScene));
    PatchVtable(device, 16, reinterpret_cast<void*>(&HookReset),
        reinterpret_cast<void**>(&g_originalReset));
    bool presentExHooked = false;
    if (isEx) {
        presentExHooked = PatchVtable(device, 121, reinterpret_cast<void*>(&HookPresentEx),
            reinterpret_cast<void**>(&g_originalPresentEx));
        PatchVtable(device, 132, reinterpret_cast<void*>(&HookResetEx),
            reinterpret_cast<void**>(&g_originalResetEx));
    }
    const bool installed = presentHooked || endSceneHooked || presentExHooked;
    if (installed) g_hookInstalled.store(true, std::memory_order_release);
    return installed;
}

bool PatchFactory(IDirect3D9* d3d, bool isEx) {
    if (!d3d) return false;
    const bool deviceHook = PatchVtable(d3d, 16, reinterpret_cast<void*>(&HookCreateDevice),
        reinterpret_cast<void**>(&g_originalCreateDevice));
    bool deviceExHook = false;
    if (isEx) {
        deviceExHook = PatchVtable(d3d, 20, reinterpret_cast<void*>(&HookCreateDeviceEx),
            reinterpret_cast<void**>(&g_originalCreateDeviceEx));
    }
    return deviceHook || deviceExHook;
}

IDirect3D9* WINAPI HookDirect3DCreate9(UINT sdkVersion) {
    g_activeFactoryHooks.fetch_add(1, std::memory_order_acq_rel);
    EnterHook();
    const Create9Function original = g_originalCreate9;
    IDirect3D9* result = original ? original(sdkVersion) : nullptr;
    if (result && !g_stop.load(std::memory_order_acquire)) PatchFactory(result, false);
    LeaveHook();
    g_activeFactoryHooks.fetch_sub(1, std::memory_order_acq_rel);
    return result;
}

HRESULT WINAPI HookDirect3DCreate9Ex(UINT sdkVersion, IDirect3D9Ex** result) {
    g_activeFactoryHooks.fetch_add(1, std::memory_order_acq_rel);
    EnterHook();
    g_d3d9ExDetected.fetch_add(1, std::memory_order_relaxed);
    const Create9ExFunction original = g_originalCreate9Ex;
    const HRESULT status = original ? original(sdkVersion, result) : D3DERR_NOTAVAILABLE;
    if (SUCCEEDED(status) && result && *result && !g_stop.load(std::memory_order_acquire)) PatchFactory(*result, true);
    LeaveHook();
    g_activeFactoryHooks.fetch_sub(1, std::memory_order_acq_rel);
    return status;
}

HRESULT STDMETHODCALLTYPE HookCreateDevice(IDirect3D9* d3d, UINT adapter, D3DDEVTYPE deviceType,
    HWND focusWindow, DWORD behaviorFlags, D3DPRESENT_PARAMETERS* parameters,
    IDirect3DDevice9** device) {
    g_activeFactoryHooks.fetch_add(1, std::memory_order_acq_rel);
    EnterHook();
    const CreateDeviceFunction original = g_originalCreateDevice;
    const HRESULT status = original ?
        original(d3d, adapter, deviceType, focusWindow, behaviorFlags, parameters, device) : D3DERR_NOTAVAILABLE;
    if (SUCCEEDED(status) && device && *device) {
        g_deviceCreated.fetch_add(1, std::memory_order_relaxed);
        if (!g_stop.load(std::memory_order_acquire)) PatchDevice(*device, false);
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
    const CreateDeviceExFunction original = g_originalCreateDeviceEx;
    const HRESULT status = original ?
        original(d3d, adapter, deviceType, focusWindow, behaviorFlags, parameters, fullscreenMode, device) :
        D3DERR_NOTAVAILABLE;
    if (SUCCEEDED(status) && device && *device) {
        g_deviceCreated.fetch_add(1, std::memory_order_relaxed);
        if (!g_stop.load(std::memory_order_acquire)) PatchDevice(*device, true);
    }
    LeaveHook();
    g_activeFactoryHooks.fetch_sub(1, std::memory_order_acq_rel);
    return status;
}

bool RenderAtPresent(IDirect3DDevice9* device) {
    if (g_endSceneObserved.exchange(true, std::memory_order_acq_rel)) return false;
    if (FAILED(device->BeginScene())) return false;
    const bool drew = RenderFrame(device);
    if (g_originalEndScene) g_originalEndScene(device);
    else device->EndScene();
    g_frameRendered.store(drew, std::memory_order_release);
    return drew;
}

HRESULT STDMETHODCALLTYPE HookEndScene(IDirect3DDevice9* device) {
    EnterHook();
    g_endSceneCalls.fetch_add(1, std::memory_order_relaxed);
    if (!g_stop.load(std::memory_order_acquire) &&
        !g_endSceneObserved.exchange(true, std::memory_order_acq_rel)) {
        g_frameRendered.store(RenderFrame(device), std::memory_order_release);
    }
    const EndSceneFunction original = g_originalEndScene;
    const HRESULT result = original ? original(device) : D3D_OK;
    LeaveHook();
    return result;
}

HRESULT STDMETHODCALLTYPE HookPresent(IDirect3DDevice9* device, const RECT* source,
    const RECT* destination, HWND overrideWindow, const RGNDATA* dirtyRegion) {
    EnterHook();
    g_presentCalls.fetch_add(1, std::memory_order_relaxed);
    if (!g_stop.load(std::memory_order_acquire) && !g_endSceneObserved.load(std::memory_order_acquire)) {
        RenderAtPresent(device);
    }
    const PresentFunction original = g_originalPresent;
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
    g_presentCalls.fetch_add(1, std::memory_order_relaxed);
    if (!g_stop.load(std::memory_order_acquire) && !g_endSceneObserved.load(std::memory_order_acquire)) {
        RenderAtPresent(device);
    }
    const PresentExFunction original = g_originalPresentEx;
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
    const ResetFunction original = g_originalReset;
    const HRESULT result = original ? original(device, parameters) : D3DERR_INVALIDCALL;
    g_deviceLost.store(FAILED(result), std::memory_order_release);
    LeaveHook();
    return result;
}

HRESULT STDMETHODCALLTYPE HookResetEx(IDirect3DDevice9Ex* device, D3DPRESENT_PARAMETERS* parameters,
    D3DDISPLAYMODEEX* mode) {
    EnterHook();
    g_resetCalls.fetch_add(1, std::memory_order_relaxed);
    const ResetExFunction original = g_originalResetEx;
    const HRESULT result = original ? original(device, parameters, mode) : D3DERR_INVALIDCALL;
    g_deviceLost.store(FAILED(result), std::memory_order_release);
    LeaveHook();
    return result;
}

bool PatchModuleImports(HMODULE module, DWORD moduleSize) {
    auto* base = reinterpret_cast<std::uint8_t*>(module);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (!dos || dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    if (dos->e_lfanew <= 0 || static_cast<DWORD>(dos->e_lfanew) > moduleSize - sizeof(IMAGE_NT_HEADERS32)) return false;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC) return false;
    const auto directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!directory.VirtualAddress || directory.Size < sizeof(IMAGE_IMPORT_DESCRIPTOR) ||
        directory.VirtualAddress > moduleSize || directory.Size > moduleSize - directory.VirtualAddress) return false;

    bool found = false;
    auto* descriptor = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + directory.VirtualAddress);
    const std::size_t descriptorCount = directory.Size / sizeof(IMAGE_IMPORT_DESCRIPTOR);
    for (std::size_t index = 0; index < descriptorCount && descriptor[index].Name != 0; ++index) {
        if (descriptor[index].Name >= moduleSize) continue;
        const char* importedModule = reinterpret_cast<const char*>(base + descriptor[index].Name);
        if (_stricmp(importedModule, "d3d9.dll") != 0) continue;
        if (!descriptor[index].OriginalFirstThunk || !descriptor[index].FirstThunk) continue;
        auto* names = reinterpret_cast<IMAGE_THUNK_DATA32*>(base + descriptor[index].OriginalFirstThunk);
        auto* addresses = reinterpret_cast<IMAGE_THUNK_DATA32*>(base + descriptor[index].FirstThunk);
        for (std::size_t thunkIndex = 0; names[thunkIndex].u1.AddressOfData != 0; ++thunkIndex) {
            if (IMAGE_SNAP_BY_ORDINAL32(names[thunkIndex].u1.Ordinal)) continue;
            const DWORD nameRva = names[thunkIndex].u1.AddressOfData;
            if (nameRva >= moduleSize) continue;
            auto* importName = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + nameRva);
            const char* name = reinterpret_cast<const char*>(importName->Name);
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
            auto* slot = reinterpret_cast<void**>(&addresses[thunkIndex].u1.Function);
            if (PatchSlot(slot, replacement, original, g_importPatches)) found = true;
        }
    }
    return found;
}

bool ProbeExistingDevice(IDirect3D9* d3d, HWND window, bool isEx) {
    if (!d3d) return false;
    D3DPRESENT_PARAMETERS parameters{};
    parameters.Windowed = TRUE;
    parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    parameters.hDeviceWindow = window;
    parameters.BackBufferFormat = D3DFMT_UNKNOWN;
    parameters.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;

    IDirect3DDevice9* device = nullptr;
    HRESULT created = D3DERR_NOTAVAILABLE;
    if (isEx && g_originalCreateDeviceEx) {
        IDirect3DDevice9Ex* deviceEx = nullptr;
        created = g_originalCreateDeviceEx(static_cast<IDirect3D9Ex*>(d3d),
            D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window,
            D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED,
            &parameters, nullptr, &deviceEx);
        if (SUCCEEDED(created) && deviceEx) {
            device = deviceEx;
            const bool hooked = PatchDevice(device, true);
            device->Release();
            return hooked;
        }
    }

    if (g_originalCreateDevice) {
        created = g_originalCreateDevice(d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL,
            window, D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED,
            &parameters, &device);
    }
    if (FAILED(created) && g_originalCreateDevice) {
        created = g_originalCreateDevice(d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_REF,
            window, D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED,
            &parameters, &device);
    }
    if (SUCCEEDED(created) && device) {
        const bool hooked = PatchDevice(device, isEx);
        device->Release();
        return hooked;
    }
    return false;
}

bool InstallFactoryHooks() {
    g_d3d9Module = LoadLibraryW(L"d3d9.dll");
    if (!g_d3d9Module) {
        g_lastError.store(1, std::memory_order_release);
        return false;
    }

    bool factoryHooked = false;
    bool deviceHooked = false;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, GetCurrentProcessId());
    if (snapshot != INVALID_HANDLE_VALUE) {
        MODULEENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        if (Module32FirstW(snapshot, &entry)) {
            do {
                if (PatchModuleImports(entry.hModule, entry.modBaseSize)) factoryHooked = true;
            } while (Module32NextW(snapshot, &entry));
        }
        CloseHandle(snapshot);
    }

    const auto create9 = reinterpret_cast<Create9Function>(GetProcAddress(g_d3d9Module, "Direct3DCreate9"));
    const auto create9Ex = reinterpret_cast<Create9ExFunction>(GetProcAddress(g_d3d9Module, "Direct3DCreate9Ex"));
    if (create9) g_originalCreate9 = create9;
    if (create9Ex) g_originalCreate9Ex = create9Ex;

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = DefWindowProcW;
    windowClass.hInstance = g_module;
    windowClass.lpszClassName = L"SynergyInternalProbeWindow";
    RegisterClassExW(&windowClass);
    HWND probeWindow = CreateWindowExW(0, windowClass.lpszClassName, L"", WS_POPUP,
        0, 0, 16, 16, nullptr, nullptr, g_module, nullptr);

    if (create9) {
        IDirect3D9* d3d = create9(D3D_SDK_VERSION);
        if (d3d) {
            factoryHooked = PatchFactory(d3d, false) || factoryHooked;
            if (probeWindow && ProbeExistingDevice(d3d, probeWindow, false)) deviceHooked = true;
            d3d->Release();
        }
    }

    if (create9Ex) {
        IDirect3D9Ex* d3dEx = nullptr;
        if (SUCCEEDED(create9Ex(D3D_SDK_VERSION, &d3dEx)) && d3dEx) {
            factoryHooked = PatchFactory(d3dEx, true) || factoryHooked;
            if (probeWindow && ProbeExistingDevice(d3dEx, probeWindow, true)) deviceHooked = true;
            d3dEx->Release();
        }
    }

    if (probeWindow) DestroyWindow(probeWindow);
    UnregisterClassW(windowClass.lpszClassName, g_module);

    if (deviceHooked) g_hookInstalled.store(true, std::memory_order_release);
    if (!factoryHooked && !deviceHooked) {
        g_lastError.store(2, std::memory_order_release);
        return false;
    }

    g_lastError.store(deviceHooked ? 0 : 3, std::memory_order_release);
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
        VirtualProtect(iterator->slot, sizeof(void*), previousProtection, &ignored);
    }
    if (success) patches.clear();
    return success;
}

bool RemoveHooks() {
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
    if (g_d3d9Module) {
        FreeLibrary(g_d3d9Module);
        g_d3d9Module = nullptr;
    }
    return true;
}


void InternalWorker() {
    Config config;
    g_configPath = (std::filesystem::path(ModuleDirectory()) / L"config.json").wstring();
    if (!LoadConfig(g_configPath, config) || !OffsetsConfigured(config)) {
        g_lastError.store(10, std::memory_order_release);
        return;
    }

    g_engineViewRootRva.store(static_cast<std::uint32_t>(config.engineViewRootRva), std::memory_order_release);
    g_viewRootCheckOffset.store(static_cast<std::uint32_t>(config.viewRootVtableCheckOffset), std::memory_order_release);
    g_viewRootExpectedMethodRva.store(static_cast<std::uint32_t>(config.viewRootExpectedMethodRva), std::memory_order_release);
    g_viewCountOffset.store(static_cast<std::uint32_t>(config.viewCountOffset), std::memory_order_release);
    g_viewArrayPointerOffset.store(static_cast<std::uint32_t>(config.viewArrayPointerOffset), std::memory_order_release);
    g_viewSingleMatrixOffset.store(static_cast<std::uint32_t>(config.viewSingleMatrixOffset), std::memory_order_release);

    g_sharedSettingsMapping = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, kInternalSettingsMappingName);
    if (g_sharedSettingsMapping) {
        g_sharedSettings = static_cast<InternalSharedSettings*>(
            MapViewOfFile(g_sharedSettingsMapping, FILE_MAP_READ, 0, 0, sizeof(InternalSharedSettings)));
    }

    auto nextAttach = std::chrono::steady_clock::time_point{};
    auto nextScan = std::chrono::steady_clock::time_point{};
    auto cached = std::make_shared<const std::vector<CachedNpc>>();
    g_cachedEntities.store(cached, std::memory_order_release);
    ScanStats scanStats{};

    while (!g_stop.load(std::memory_order_acquire)) {
        const auto now = std::chrono::steady_clock::now();

        if (g_sharedSettings) {
            config.maxDistance = static_cast<float>(InterlockedCompareExchange(&g_sharedSettings->maxDistance, 0, 0));
            config.showFriendlyNpc = InterlockedCompareExchange(&g_sharedSettings->showFriendly, 0, 0) != 0;
            config.boxStyle = InterlockedCompareExchange(&g_sharedSettings->boxStyle, 0, 0);
            config.internalVisible = InterlockedCompareExchange(&g_sharedSettings->internalVisible, 0, 0) != 0;
        }
        g_visible.store(config.internalVisible, std::memory_order_release);

        if (!g_process.handle) {
            if (now >= nextAttach) {
                if (AttachCurrentProcess(g_process, config)) {
                    g_clientBaseDiagnostic.store(static_cast<std::uint32_t>(g_process.clientBase), std::memory_order_release);
                    g_engineBaseDiagnostic.store(static_cast<std::uint32_t>(g_process.engineBase), std::memory_order_release);
                    nextScan = std::chrono::steady_clock::time_point{};
                    g_lastError.store(0, std::memory_order_release);
                } else {
                    g_lastError.store(11, std::memory_order_release);
                }
                nextAttach = now + std::chrono::milliseconds(1000);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }

        if (now >= nextScan) {
            g_scanComplete.store(false, std::memory_order_release);
            ScanStats freshStats{};
            const auto scanStart = std::chrono::steady_clock::now();
            auto freshCache = ScanNpcEntities(g_process, config, config.showFriendlyNpc, freshStats);
            const auto scanEnd = std::chrono::steady_clock::now();
            if (freshStats.scanComplete) {
                g_cachedEntities.store(
                    std::make_shared<const std::vector<CachedNpc>>(std::move(freshCache)),
                    std::memory_order_release);
                scanStats = freshStats;
                g_scanComplete.store(true, std::memory_order_release);
            } else {
                g_lastError.store(20, std::memory_order_release);
            }
            nextScan = now + std::chrono::milliseconds(500);
            if (std::chrono::duration<double, std::milli>(scanEnd - scanStart).count() > 2.0) {
                wchar_t message[128]{};
                swprintf_s(message, L"SynergyInternal spike: full_scan %.2f ms\n",
                    std::chrono::duration<double, std::milli>(scanEnd - scanStart).count());
                OutputDebugStringW(message);
            }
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

        if (!matrixValid) {
            g_lastError.store(100 + static_cast<std::uint32_t>(matrixDiagnostics.failureStage), std::memory_order_release);
        } else if (g_lastError.load(std::memory_order_acquire) >= 100) {
            g_lastError.store(0, std::memory_order_release);
        }

        auto frame = std::make_shared<InternalFrame>();
        frame->style = config.boxStyle == 0 ? BoxStyle::TwoD : BoxStyle::ThreeD;
        if (matrixValid && g_process.gameWindow && IsWindow(g_process.gameWindow)) {
            RECT client{};
            if (GetClientRect(g_process.gameWindow, &client)) {
                const auto activeCache = g_cachedEntities.load(std::memory_order_acquire);
                if (activeCache && !activeCache->empty()) {
                    ScanStats liveStats = scanStats;
                    const auto snapshots = ReadCachedNpcSnapshots(g_process, config, *activeCache, liveStats);
                    g_entityCount.store(static_cast<std::uint32_t>(liveStats.validEntities), std::memory_order_release);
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

        g_frame.store(std::move(frame), std::memory_order_release);
        if (std::chrono::duration<double, std::milli>(matrixEnd - matrixStart).count() > 2.0) {
            wchar_t message[128]{};
            swprintf_s(message, L"SynergyInternal spike: matrix_read %.2f ms\n",
                std::chrono::duration<double, std::milli>(matrixEnd - matrixStart).count());
            OutputDebugStringW(message);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }

    CloseProcess(g_process);
    if (g_sharedSettings) {
        UnmapViewOfFile(g_sharedSettings);
        g_sharedSettings = nullptr;
    }
    if (g_sharedSettingsMapping) {
        CloseHandle(g_sharedSettingsMapping);
        g_sharedSettingsMapping = nullptr;
    }
}

DWORD WINAPI InitializeThread(LPVOID) {
    const bool hooksInstalled = InstallFactoryHooks();
    g_ready.store(hooksInstalled, std::memory_order_release);
    if (hooksInstalled) {
        g_worker = std::thread(InternalWorker);
    }
    return 0;
}

bool StopInternal() {
    g_stop.store(true, std::memory_order_release);
    if (g_worker.joinable()) g_worker.join();
    const bool hooksRemoved = RemoveHooks();
    g_frame.store(std::shared_ptr<const InternalFrame>{}, std::memory_order_release);
    g_ready.store(false, std::memory_order_release);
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

extern "C" __declspec(dllexport) DWORD WINAPI SynergyInternalGetDiagnostics(LPVOID output) {
    if (!output) return 0;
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
    __try {
        *static_cast<InternalDiagnostics*>(output) = diagnostics;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    return 1;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = instance;
        DisableThreadLibraryCalls(instance);
        HANDLE thread = CreateThread(nullptr, 0, InitializeThread, nullptr, 0, nullptr);
        if (thread) CloseHandle(thread);
    } else if (reason == DLL_PROCESS_DETACH) {
        g_stop.store(true, std::memory_order_release);
    }
    return TRUE;
}
