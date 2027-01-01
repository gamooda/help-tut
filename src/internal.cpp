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
std::atomic_ulong g_presentCalls{0};
std::atomic_ulong g_endSceneCalls{0};
std::atomic_ulong g_deviceCreated{0};
std::atomic_ulong g_d3d9ExDetected{0};
std::atomic_ulong g_resetCalls{0};
std::atomic_ulong g_entityCount{0};
std::atomic_ulong g_lastError{0};
std::atomic_ulong g_matrixFailureStage{0};
std::atomic_ulong g_matrixAddress{0};
std::atomic_ulong g_matrixRva{0};
std::atomic_bool g_matrixValid{false};
std::atomic_bool g_scanComplete{false};
std::atomic<std::shared_ptr<const InternalFrame>> g_frame;
std::atomic<std::shared_ptr<const std::vector<CachedNpc>>> g_cachedEntities;
std::thread g_worker;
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
HRESULT STDMETHODCALLTYPE HookEndScene(IDirect3DDevice9* device) {
    g_activeHooks.fetch_add(1, std::memory_order_acq_rel);
    if (!g_stop.load(std::memory_order_acquire)) RenderFrame(device);
    const EndSceneFunction original = g_originalEndScene;
    const HRESULT result = original ? original(device) : D3D_OK;
    g_activeHooks.fetch_sub(1, std::memory_order_acq_rel);
    return result;
}

bool InstallEndSceneHook() {
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = DefWindowProcW;
    windowClass.hInstance = g_module;
    windowClass.lpszClassName = L"SynergyInternalD3D9Probe";
    RegisterClassExW(&windowClass);

    HWND window = CreateWindowExW(0, windowClass.lpszClassName, L"", WS_POPUP,
        0, 0, 8, 8, nullptr, nullptr, g_module, nullptr);
    if (!window) return false;

    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!d3d) {
        DestroyWindow(window);
        UnregisterClassW(windowClass.lpszClassName, g_module);
        return false;
    }

    D3DPRESENT_PARAMETERS parameters{};
    parameters.Windowed = TRUE;
    parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    parameters.hDeviceWindow = window;
    parameters.BackBufferFormat = D3DFMT_UNKNOWN;
    parameters.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;

    IDirect3DDevice9* device = nullptr;
    HRESULT created = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window,
        D3DCREATE_SOFTWARE_VERTEXPROCESSING, &parameters, &device);
    if (FAILED(created)) {
        created = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_REF, window,
            D3DCREATE_SOFTWARE_VERTEXPROCESSING, &parameters, &device);
    }

    bool installed = false;
    if (SUCCEEDED(created) && device) {
        auto table = *reinterpret_cast<void***>(device);
        g_endSceneSlot = &table[42];
        g_originalEndScene = reinterpret_cast<EndSceneFunction>(*g_endSceneSlot);
        DWORD previousProtection = 0;
        if (VirtualProtect(g_endSceneSlot, sizeof(void*), PAGE_EXECUTE_READWRITE, &previousProtection)) {
            InterlockedExchangePointer(reinterpret_cast<void* volatile*>(g_endSceneSlot),
                reinterpret_cast<void*>(&HookEndScene));
            DWORD ignored = 0;
            VirtualProtect(g_endSceneSlot, sizeof(void*), previousProtection, &ignored);
            installed = true;
        }
        device->Release();
    }

    d3d->Release();
    DestroyWindow(window);
    UnregisterClassW(windowClass.lpszClassName, g_module);
    return installed;
}

bool RemoveEndSceneHook() {
    if (!g_endSceneSlot || !g_originalEndScene) return true;
    DWORD previousProtection = 0;
    if (!VirtualProtect(g_endSceneSlot, sizeof(void*), PAGE_EXECUTE_READWRITE, &previousProtection)) return false;

    void* current = *g_endSceneSlot;
    const bool owned = current == reinterpret_cast<void*>(&HookEndScene);
    const bool alreadyRestored = current == reinterpret_cast<void*>(g_originalEndScene);
    if (owned) {
        InterlockedExchangePointer(reinterpret_cast<void* volatile*>(g_endSceneSlot),
            reinterpret_cast<void*>(g_originalEndScene));
    }

    DWORD ignored = 0;
    VirtualProtect(g_endSceneSlot, sizeof(void*), previousProtection, &ignored);
    if (!owned && !alreadyRestored) return false;
    g_endSceneSlot = nullptr;
    return true;
}

void InternalWorker() {
    Config config;
    g_configPath = (std::filesystem::path(ModuleDirectory()) / L"config.json").wstring();
    LoadConfig(g_configPath, config);
    g_visible.store(config.internalVisible, std::memory_order_release);

    auto nextAttach = std::chrono::steady_clock::time_point{};
    auto nextScan = std::chrono::steady_clock::now();
    auto nextConfig = std::chrono::steady_clock::now();
    std::vector<CachedNpc> cached;
    ScanStats stats{};

    while (!g_stop.load(std::memory_order_acquire)) {
        const auto now = std::chrono::steady_clock::now();

        if (now >= nextConfig) {
            Config updated = config;
            if (LoadConfig(g_configPath, updated)) {
                config = std::move(updated);
                g_visible.store(config.internalVisible, std::memory_order_release);
            }
            nextConfig = now + std::chrono::milliseconds(150);
        }

        if (!g_process.handle) {
            if (now >= nextAttach) {
                if (AttachProcess(g_process, config) && g_process.layoutValidated) {
                    nextScan = now;
                } else {
                    CloseProcess(g_process);
                }
                nextAttach = now + std::chrono::milliseconds(1000);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }

        float matrix[16]{};
        const bool matrixValid = ReadWorldToScreenMatrix(g_process, config, matrix);
        if (now >= nextScan) {
            cached = ScanNpcEntities(g_process, config, config.showFriendlyNpc, stats);
            nextScan = now + std::chrono::milliseconds(500);
        }

        auto frame = std::make_shared<InternalFrame>();
        frame->style = config.boxStyle == 0 ? BoxStyle::TwoD : BoxStyle::ThreeD;
        if (matrixValid && g_process.gameWindow && IsWindow(g_process.gameWindow)) {
            RECT client{};
            if (GetClientRect(g_process.gameWindow, &client)) {
                const auto snapshots = ReadCachedNpcSnapshots(g_process, config, cached, stats);
                frame->markers = ProjectNpcMarkers(snapshots, matrix,
                    client.right - client.left, client.bottom - client.top, config.maxDistance);
            }
        }
        g_frame.store(std::move(frame), std::memory_order_release);
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }

    CloseProcess(g_process);
}

DWORD WINAPI InitializeThread(LPVOID) {
    if (InstallEndSceneHook()) {
        g_worker = std::thread(InternalWorker);
        g_ready.store(true, std::memory_order_release);
    }
    return 0;
}

bool StopInternal() {
    g_stop.store(true, std::memory_order_release);
    const bool hookRemoved = RemoveEndSceneHook();
    if (g_worker.joinable()) g_worker.join();
    while (g_activeHooks.load(std::memory_order_acquire) != 0) Sleep(1);
    g_frame.store(std::shared_ptr<const InternalFrame>{}, std::memory_order_release);
    g_ready.store(false, std::memory_order_release);
    if (!hookRemoved) return false;
    g_originalEndScene = nullptr;
    return true;
}
}

extern "C" __declspec(dllexport) DWORD WINAPI SynergyInternalStop(LPVOID) {
    return StopInternal() ? 1 : 0;
}

extern "C" __declspec(dllexport) DWORD WINAPI SynergyInternalReady(LPVOID) {
    return g_ready.load(std::memory_order_acquire) ? 1 : 0;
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
