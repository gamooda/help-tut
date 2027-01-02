#include "config.hpp"
#include "process.hpp"
#include "overlay.hpp"
#include "injector.hpp"
#include "internal_api.hpp"
#include "logging.hpp"

#include <windows.h>
#include <filesystem>
#include <cwchar>
#include <string>
#include <vector>
#include <thread>
#include <mutex>
#include <atomic>
#include <chrono>
#include <algorithm>
#include <cmath>
#include <utility>
#include <commctrl.h>
#include <mmsystem.h>
#include <fstream>
#include <cctype>
#include <iterator>
#include <memory>
#include <array>
#include <new>

namespace {
constexpr int ID_EXIT = 1004;
constexpr int ID_HOTKEY = 1005;
constexpr int ID_TIMER = 1006;
constexpr int ID_FRIENDLY = 1008;
constexpr int ID_BOX_STYLE = 1009;
constexpr int ID_DISTANCE_SLIDER = 1010;
constexpr int ID_DISTANCE_VALUE = 1011;
constexpr int ID_RENDER_MODE = 1012;
constexpr int ID_INJECT_INTERNAL = 1013;
constexpr int ID_UNLOAD_INTERNAL = 1014;
constexpr int ID_AUTO_BHOP = 1015;
constexpr int ID_AIMBOT = 1016;
constexpr int ID_SHOW_FOV = 1017;
constexpr int ID_AIM_FOV = 1018;
constexpr int ID_AIM_TARGET = 1019;
constexpr int ID_AIM_ACTIVATION = 1020;
constexpr int HOTKEY_ID = 2001;
constexpr UINT WM_INJECT_FINISHED = WM_APP + 32;

HWND g_mainWindow = nullptr;
HWND g_gameStatus = nullptr;
HWND g_offsetStatus = nullptr;
HWND g_overlayStatus = nullptr;
HWND g_scanStatus = nullptr;
HWND g_hotkeyCombo = nullptr;
HWND g_friendlyCheck = nullptr;
HWND g_boxStyleCombo = nullptr;
HWND g_distanceSlider = nullptr;
HWND g_distanceValue = nullptr;
HWND g_renderModeCombo = nullptr;
HWND g_internalStatus = nullptr;
HWND g_injectButton = nullptr;
HWND g_unloadButton = nullptr;
HWND g_autoBhopCheck = nullptr;
HWND g_aimbotCheck = nullptr;
HWND g_showFovCircleCheck = nullptr;
HWND g_aimFovSlider = nullptr;
HWND g_aimFovValue = nullptr;
HWND g_aimTargetCombo = nullptr;
HWND g_aimActivationCombo = nullptr;
HWND g_overlayWindow = nullptr;
HINSTANCE g_instance = nullptr;
Config g_config;
ProcessState g_process;
bool g_offsetsReady = false;
bool g_overlayRunning = false;
bool g_overlayVisible = true;
bool g_gameWasForeground = false;
bool g_internalMode = false;
bool g_internalLoaded = false;
bool g_internalReady = false;
bool g_internalVisible = true;
std::atomic_bool g_injecting{false};
UINT g_hotkey = VK_F8;
std::atomic_bool g_workerStop{true};
std::atomic_bool g_workerPaused{false};
std::atomic<float> g_maxDistance{5000.0f};
std::atomic_bool g_showFriendlyNpc{false};
std::atomic_int g_boxStyleSelection{1};
std::atomic_bool g_autoBhop{false};
std::atomic_bool g_aimbotEnabled{false};
std::atomic_bool g_showFovCircle{false};
std::atomic<float> g_aimFov{12.0f};
std::atomic_int g_aimTarget{0};
std::atomic_bool g_aimOnFire{true};
std::chrono::steady_clock::time_point g_nextExternalJumpPulse{};
std::chrono::steady_clock::time_point g_nextExternalAimMove{};
std::atomic_int g_overlayWidth{0};
std::atomic_int g_overlayHeight{0};
std::thread g_worker;
std::atomic_bool g_scanWorkerStop{true};
std::thread g_scanWorker;
class NpcCacheExchange {
    std::atomic<std::shared_ptr<const std::vector<CachedNpc>>> snapshot_{};
    std::atomic<std::uint64_t> sequence_{0};

public:
    void Publish(std::shared_ptr<const std::vector<CachedNpc>> next) {
        sequence_.fetch_add(1, std::memory_order_acq_rel);
        snapshot_.store(std::move(next), std::memory_order_release);
        sequence_.fetch_add(1, std::memory_order_release);
    }

    std::shared_ptr<const std::vector<CachedNpc>> Read() const {
        for (int attempt = 0; attempt < 16; ++attempt) {
            const auto before = sequence_.load(std::memory_order_acquire);
            if ((before & 1) != 0) continue;
            auto snapshot = snapshot_.load(std::memory_order_acquire);
            const auto after = sequence_.load(std::memory_order_acquire);
            if (before == after && (after & 1) == 0) return snapshot;
        }
        return snapshot_.load(std::memory_order_acquire);
    }
};

NpcCacheExchange g_cachedEntities;
std::atomic<ScanStats> g_fullScanStats{ScanStats{}};
std::atomic<double> g_windowUpdateMs{0.0};
struct FrameSnapshot {
    std::vector<EntityMarker> markers;
    ScanStats stats;
};

class SnapshotExchange {
    static constexpr int Dirty = 4;
    std::array<FrameSnapshot, 3> buffers_{};
    int back_ = 1;
    int front_ = 0;
    std::atomic<int> middle_{2};
    std::atomic<std::uint64_t> sequence_{0};

public:
    void Publish(std::vector<EntityMarker> markers, const ScanStats& stats) {
        auto& frame = buffers_[back_];
        frame.markers = std::move(markers);
        frame.stats = stats;
        const int previous = middle_.exchange(back_ | Dirty, std::memory_order_release);
        back_ = previous & 3;
        sequence_.fetch_add(1, std::memory_order_release);
    }

    const FrameSnapshot& Consume() {
        int middle = middle_.load(std::memory_order_acquire);
        while ((middle & Dirty) != 0) {
            if (middle_.compare_exchange_weak(middle, front_,
                std::memory_order_acq_rel, std::memory_order_acquire)) {
                front_ = middle & 3;
                break;
            }
        }
        return buffers_[front_];
    }

    std::uint64_t Sequence() const {
        return sequence_.load(std::memory_order_acquire);
    }
};

SnapshotExchange g_snapshotExchange;
std::atomic<ScanStats> g_latestStats{ScanStats{}};
std::atomic_bool g_renderStop{true};
std::thread g_renderThread;
std::atomic<std::uint64_t> g_renderVersion{0};
std::atomic<LONG> g_renderLeft{0};
std::atomic<LONG> g_renderTop{0};
std::atomic<LONG> g_renderRight{0};
std::atomic<LONG> g_renderBottom{0};
std::atomic_bool g_renderVisible{false};
std::atomic_int g_renderStyle{1};
std::wstring g_lastScanStatus;
std::chrono::steady_clock::time_point g_nextAttachTry{};
std::chrono::steady_clock::time_point g_nextWindowRefresh{};
std::wstring g_configPath;
std::wstring g_internalDllPath;
std::chrono::steady_clock::time_point g_nextInternalPoll{};
HANDLE g_internalSettingsMapping = nullptr;
InternalSharedSettings* g_internalSharedSettings = nullptr;
RECT g_lastRenderBounds{};
bool g_hasLastRenderBounds = false;
bool g_lastRenderVisible = false;
int g_lastRenderStyle = 1;
bool g_lastRenderShowFov = false;
float g_lastRenderFov = -1.0f;

void UpdateInternalUi(bool pollModule);
void UpdateOverlay();
float CalculateFovRadius(int width, int height, float fov);

std::wstring ExecutableDirectory() {
    std::wstring path(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    path.resize(length);
    return std::filesystem::path(path).parent_path().wstring();
}

void WriteSpikeLog(const wchar_t* operation, double elapsedMs, const wchar_t* stage = L"n/a") {
    static std::atomic<ULONGLONG> lastFullScan{0};
    static std::atomic<ULONGLONG> lastScanList{0};
    static std::atomic<ULONGLONG> lastScanMetadata{0};
    static std::atomic<ULONGLONG> lastScanClassification{0};
    static std::atomic<ULONGLONG> lastSwap{0};
    static std::atomic<ULONGLONG> lastDraw{0};
    static std::atomic<ULONGLONG> lastWindow{0};
    static std::atomic<ULONGLONG> lastTick{0};
    std::atomic<ULONGLONG>* gate = &lastTick;
    const char* name = "unknown";
    if (wcscmp(operation, L"full_scan") == 0) {
        name = "full_scan";
        gate = &lastFullScan;
        if (wcscmp(stage, L"entity_list_read") == 0) gate = &lastScanList;
        else if (wcscmp(stage, L"clientclass_recvtable") == 0) gate = &lastScanMetadata;
        else if (wcscmp(stage, L"entity_classification") == 0) gate = &lastScanClassification;
    } else if (wcscmp(operation, L"cache_swap") == 0) {
        name = "cache_swap";
        gate = &lastSwap;
    } else if (wcscmp(operation, L"draw") == 0) {
        name = "draw";
        gate = &lastDraw;
    } else if (wcscmp(operation, L"window_update") == 0) {
        name = "window_update";
        gate = &lastWindow;
    } else if (wcscmp(operation, L"matrix_read") == 0) name = "matrix_read";
    else if (wcscmp(operation, L"npc_read") == 0) name = "npc_read";
    else if (wcscmp(operation, L"projection") == 0) name = "projection";

    const ULONGLONG now = GetTickCount64();
    ULONGLONG previous = gate->load(std::memory_order_relaxed);
    if (now - previous < 250 ||
        !gate->compare_exchange_strong(previous, now, std::memory_order_relaxed)) return;
    synergylog::Write(nullptr, L"SynergyOverlay.log",
        "SPIKE operation=%s stage=%ls duration_ms=%.3f", name, stage, elapsedMs);
}
void PublishInternalSettings() {
    if (!g_internalSharedSettings) return;
    InterlockedExchange(&g_internalSharedSettings->maxDistance,
        static_cast<LONG>(std::lround(g_maxDistance.load())));
    InterlockedExchange(&g_internalSharedSettings->showFriendly,
        g_showFriendlyNpc.load() ? 1 : 0);
    InterlockedExchange(&g_internalSharedSettings->boxStyle,
        g_boxStyleSelection.load());
    InterlockedExchange(&g_internalSharedSettings->internalVisible,
        g_internalVisible ? 1 : 0);
    InterlockedExchange(&g_internalSharedSettings->hotkey, static_cast<LONG>(g_hotkey));
    InterlockedExchange(&g_internalSharedSettings->autoBhop, g_autoBhop.load() ? 1 : 0);
    InterlockedExchange(&g_internalSharedSettings->aimbotEnabled, g_aimbotEnabled.load() ? 1 : 0);
    InterlockedExchange(&g_internalSharedSettings->aimFov, static_cast<LONG>(std::lround(g_aimFov.load())));
    InterlockedExchange(&g_internalSharedSettings->showFovCircle, g_showFovCircle.load() ? 1 : 0);
    InterlockedExchange(&g_internalSharedSettings->aimTarget, g_aimTarget.load());
    InterlockedExchange(&g_internalSharedSettings->aimOnFire, g_aimOnFire.load() ? 1 : 0);
}

bool InitializeInternalSettings() {
    g_internalSettingsMapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr,
        PAGE_READWRITE, 0, sizeof(InternalSharedSettings), kInternalSettingsMappingName);
    if (!g_internalSettingsMapping) return false;
    g_internalSharedSettings = static_cast<InternalSharedSettings*>(
        MapViewOfFile(g_internalSettingsMapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0,
            sizeof(InternalSharedSettings)));
    if (!g_internalSharedSettings) {
        CloseHandle(g_internalSettingsMapping);
        g_internalSettingsMapping = nullptr;
        return false;
    }
    PublishInternalSettings();
    return true;
}

void CloseInternalSettings() {
    if (g_internalSharedSettings) UnmapViewOfFile(g_internalSharedSettings);
    if (g_internalSettingsMapping) CloseHandle(g_internalSettingsMapping);
    g_internalSharedSettings = nullptr;
    g_internalSettingsMapping = nullptr;
}

BoxStyle SelectedBoxStyle() {
    return g_boxStyleSelection.load() == 0 ? BoxStyle::TwoD : BoxStyle::ThreeD;
}

void PublishSnapshot(std::vector<EntityMarker> markers, const ScanStats& stats) {
    g_snapshotExchange.Publish(std::move(markers), stats);
    g_latestStats.store(stats, std::memory_order_release);
}

void PublishRenderFrame(const RECT& bounds, bool visible) {
    const int style = static_cast<int>(SelectedBoxStyle());
    const bool showFov = g_showFovCircle.load(std::memory_order_acquire);
    const float aimFov = g_aimFov.load(std::memory_order_acquire);
    const bool fovChanged = showFov != g_lastRenderShowFov || std::abs(aimFov - g_lastRenderFov) > 0.01f;
    const bool boundsChanged = !g_hasLastRenderBounds ||
        std::abs(bounds.left - g_lastRenderBounds.left) > 1 ||
        std::abs(bounds.top - g_lastRenderBounds.top) > 1 ||
        std::abs(bounds.right - g_lastRenderBounds.right) > 1 ||
        std::abs(bounds.bottom - g_lastRenderBounds.bottom) > 1;
    if (!boundsChanged && visible == g_lastRenderVisible && style == g_lastRenderStyle && !fovChanged) return;

    g_renderVersion.fetch_add(1, std::memory_order_seq_cst);
    g_renderLeft.store(bounds.left, std::memory_order_seq_cst);
    g_renderTop.store(bounds.top, std::memory_order_seq_cst);
    g_renderRight.store(bounds.right, std::memory_order_seq_cst);
    g_renderBottom.store(bounds.bottom, std::memory_order_seq_cst);
    g_renderVisible.store(visible, std::memory_order_seq_cst);
    g_renderStyle.store(style, std::memory_order_seq_cst);
    g_renderVersion.fetch_add(1, std::memory_order_seq_cst);
    g_lastRenderBounds = bounds;
    g_lastRenderVisible = visible;
    g_lastRenderStyle = style;
    g_lastRenderShowFov = showFov;
    g_lastRenderFov = aimFov;
    g_hasLastRenderBounds = true;
}

void OverlayRenderThread() {
    std::uint64_t lastRenderVersion = 0;
    std::uint64_t lastSnapshotVersion = 0;
    while (!g_renderStop.load(std::memory_order_seq_cst)) {
        const std::uint64_t versionStart = g_renderVersion.load(std::memory_order_acquire);
        if (versionStart != 0 && (versionStart & 1) == 0 && g_overlayWindow) {
            RECT bounds{
                g_renderLeft.load(std::memory_order_seq_cst),
                g_renderTop.load(std::memory_order_relaxed),
                g_renderRight.load(std::memory_order_relaxed),
                g_renderBottom.load(std::memory_order_relaxed)
            };
            const bool visible = g_renderVisible.load(std::memory_order_relaxed);
            const auto style = g_renderStyle.load(std::memory_order_relaxed) == 0 ?
                BoxStyle::TwoD : BoxStyle::ThreeD;
            const std::uint64_t versionEnd = g_renderVersion.load(std::memory_order_acquire);
            const std::uint64_t snapshotVersion = g_snapshotExchange.Sequence();

            if (versionStart == versionEnd &&
                (versionEnd != lastRenderVersion || snapshotVersion != lastSnapshotVersion)) {
                const FrameSnapshot& snapshot = g_snapshotExchange.Consume();
                const auto updateStart = std::chrono::steady_clock::now();
                const int width = bounds.right - bounds.left;
                const int height = bounds.bottom - bounds.top;
                const float fovRadius = CalculateFovRadius(width, height, g_aimFov.load(std::memory_order_acquire));
                UpdateOverlayWindow(g_overlayWindow, bounds, snapshot.markers, visible, style,
                    g_showFovCircle.load(std::memory_order_acquire), fovRadius);
                const double updateMs = std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - updateStart).count();
                g_windowUpdateMs.store(updateMs, std::memory_order_release);
                
                lastRenderVersion = versionEnd;
                lastSnapshotVersion = snapshotVersion;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

void StartRenderThread() {
    if (g_renderThread.joinable()) return;
    g_renderStop.store(false, std::memory_order_release);
    g_renderThread = std::thread(OverlayRenderThread);
}

void StopRenderThread() {
    g_renderStop.store(true, std::memory_order_release);
    if (g_renderThread.joinable()) g_renderThread.join();
}

void SetOverlayStatus() {
    const wchar_t* mode = g_internalMode ? L"Internal" : L"External";
    const wchar_t* state = g_internalMode ?
        (g_internalVisible ? L"Internal visible" : L"Internal hidden") :
        (!g_overlayRunning ? L"Waiting for Synergy" : (g_overlayVisible ? L"External visible" : L"External hidden"));
    const wchar_t* box = g_boxStyleSelection.load() == 0 ? L"2D" : L"3D";
    const wchar_t* friendly = g_showFriendlyNpc.load() ? L"friendly ON" : L"friendly OFF";
    const wchar_t* key = g_hotkey == VK_INSERT ? L"Insert" : L"F8";
    const wchar_t* bhop = g_autoBhop.load() ? L"bhop ON" : L"bhop OFF";
    const wchar_t* aim = g_aimbotEnabled.load() ? L"aim ON" : L"aim OFF";
    const std::wstring text = std::wstring(L"Mode: ") + mode + L" | " + state + L" | " + box + L" | " + friendly + L" | " + bhop + L" | " + aim + L" | " + key;
    if (g_overlayStatus) SetWindowTextW(g_overlayStatus, text.c_str());
    if (g_mainWindow) SetWindowTextW(g_mainWindow, g_internalMode ?
        L"SynergyOverlay | Internal" : L"SynergyOverlay | External");
}

void SetScanStatus(const ScanStats& stats) {
    wchar_t text[1400]{};
    if (!stats.matrixValid) {
        wcscpy_s(text, L"Waiting for an active in-game camera");
    } else if (!stats.indexRead) {
        wcscpy_s(text, L"NPC scan: entity index unavailable");
    } else if (!stats.entityListRead) {
        swprintf_s(text, L"NPC scan: entity list unreadable | index %d", stats.highestIndex);
    } else {
        swprintf_s(text,
            L"Slots %d | pointers %d | vtables %d | classes %d | teams %d | life %d | bbox %d | reused %d | rejected %d\nHostile %d | friendly %d | valid %d | boxes %d | ClientClass %d | HP netvars %d | ARM netvars %d\nMatrix %.0f Hz | markers %.0f Hz | matrix age %.2f ms | draw age %.2f ms | frame %.2f ms | HP off 0x%llX | value %d | hasHealth %d\nMax tick %.2f ms | skipped %llu | scan %.2f | matrix %.2f | NPC %.2f | window %.2f ms | spike %d",
            stats.slotsRead, stats.nonNullPointers, stats.moduleVtables, stats.classMatches,
            stats.teamMatches, stats.lifeStatePassed, stats.bboxPassed, stats.boundsReused, stats.boundsRejected, stats.hostileMatches,
            stats.friendlyMatches, stats.validEntities, stats.projectedEntities,
            stats.clientClasses, stats.netvarHealth, stats.netvarArmor,
            stats.matrixTicksPerSecond, stats.markerTicksPerSecond, stats.matrixAgeMs,
            stats.drawAgeMs, stats.frameTimeMs, static_cast<unsigned long long>(stats.healthOffset),
            stats.healthSample, stats.healthHasValue ? 1 : 0, stats.maxTickMs,
            static_cast<unsigned long long>(stats.skippedFrames), stats.scanDurationMs,
            stats.matrixDurationMs, stats.npcReadDurationMs, stats.windowUpdateMs, stats.spikeOperation);
    }

    const std::wstring value(text);
    if (value != g_lastScanStatus) {
        g_lastScanStatus = value;
        SetWindowTextW(g_scanStatus, value.c_str());
    }
}

void UpdateDistanceValue() {
    const int distance = static_cast<int>(std::lround(g_maxDistance.load()));
    const std::wstring value = distance == 0 ? L"∞" : std::to_wstring(distance) + L" units";
    if (g_distanceValue) SetWindowTextW(g_distanceValue, value.c_str());
}

void SaveConfigValue(const std::string& key, const std::string& updated) {
    if (g_configPath.empty()) return;
    std::ifstream input(g_configPath, std::ios::binary);
    if (!input) return;
    std::string json((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    const std::string token = "\""+ key + "\"";
    const auto keyPosition = json.find(token);
    if (keyPosition == std::string::npos) return;
    const auto colon = json.find(':', keyPosition + token.size());
    if (colon == std::string::npos) return;
    std::size_t begin = colon + 1;
    while (begin < json.size() && std::isspace(static_cast<unsigned char>(json[begin]))) ++begin;
    std::size_t end = begin;
    while (end < json.size() && json[end] != ',' && json[end] != '}' &&
        !std::isspace(static_cast<unsigned char>(json[end]))) ++end;
    if (begin == end) return;
    json.replace(begin, end - begin, updated);
    const std::wstring temporaryPath = g_configPath + L".tmp";
    {
        std::ofstream output(temporaryPath, std::ios::binary | std::ios::trunc);
        if (!output) return;
        output.write(json.data(), static_cast<std::streamsize>(json.size()));
        if (!output.good()) return;
    }
    MoveFileExW(temporaryPath.c_str(), g_configPath.c_str(),
        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}

void SaveMaxDistance() {
    SaveConfigValue("max_distance", std::to_string(static_cast<int>(std::lround(g_maxDistance.load()))));
}

void UpdateDistanceFromControl(bool save) {
    if (!g_distanceSlider) return;
    const int position = static_cast<int>(SendMessageW(g_distanceSlider, TBM_GETPOS, 0, 0));
    const float distance = static_cast<float>(std::clamp(position, 0, 200) * 100);
    g_maxDistance.store(distance);
    g_config.maxDistance = distance;
    UpdateDistanceValue();
    PublishInternalSettings();
    if (save || g_internalMode) SaveMaxDistance();
}

float CalculateFovRadius(int width, int height, float fov) {
    if (width <= 0 || height <= 0 || fov <= 0.0f) return 0.0f;
    if (fov >= 179.0f) return static_cast<float>(std::max(width, height));
    const float radians = std::clamp(fov, 0.0f, 179.0f) * 0.00872664625997f;
    return std::clamp(static_cast<float>(height) * 0.5f * std::tan(radians),
        0.0f, static_cast<float>(std::max(width, height)));
}

void PulseExternalSpace() {
    INPUT input[2]{};
    input[0].type = INPUT_KEYBOARD;
    input[0].ki.wVk = VK_SPACE;
    input[0].ki.dwFlags = KEYEVENTF_KEYUP;
    input[1].type = INPUT_KEYBOARD;
    input[1].ki.wVk = VK_SPACE;
    SendInput(2, input, sizeof(INPUT));
}

void UpdateExternalBhop() {
    if (!g_autoBhop.load(std::memory_order_acquire) ||
        (GetAsyncKeyState(VK_SPACE) & 0x8000) == 0) return;
    const auto now = std::chrono::steady_clock::now();
    if (now < g_nextExternalJumpPulse) return;
    g_nextExternalJumpPulse = now + std::chrono::milliseconds(65);
    PulseExternalSpace();
}

void UpdateExternalAim(const std::vector<EntityMarker>& markers, int width, int height) {
    if (!g_aimbotEnabled.load(std::memory_order_acquire) ||
        (g_aimOnFire.load(std::memory_order_acquire) &&
            (GetAsyncKeyState(VK_LBUTTON) & 0x8000) == 0) ||
        width <= 0 || height <= 0) return;
    const auto now = std::chrono::steady_clock::now();
    if (now < g_nextExternalAimMove) return;
    g_nextExternalAimMove = now + std::chrono::milliseconds(12);
    const float radius = CalculateFovRadius(width, height, g_aimFov.load(std::memory_order_acquire));
    if (radius <= 1.0f) return;
    const float centerX = static_cast<float>(width) * 0.5f;
    const float centerY = static_cast<float>(height) * 0.5f;
    float bestDistance = radius * radius;
    float bestX = centerX;
    float bestY = centerY;
    bool found = false;
    for (const auto& marker : markers) {
        if (marker.friendly) continue;
        const float markerHeight = static_cast<float>(marker.bounds.bottom - marker.bounds.top);
        const float targetX = static_cast<float>(marker.bounds.left + marker.bounds.right) * 0.5f;
        const float targetY = static_cast<float>(marker.bounds.top) +
            (g_aimTarget.load(std::memory_order_acquire) == 0 ? markerHeight * 0.18f : markerHeight * 0.48f);
        const float dx = targetX - centerX;
        const float dy = targetY - centerY;
        const float distance = dx * dx + dy * dy;
        if (distance < bestDistance) {
            bestDistance = distance;
            bestX = targetX;
            bestY = targetY;
            found = true;
        }
    }
    if (!found) return;
    const LONG moveX = static_cast<LONG>(std::clamp((bestX - centerX) * 0.22f, -48.0f, 48.0f));
    const LONG moveY = static_cast<LONG>(std::clamp((bestY - centerY) * 0.22f, -48.0f, 48.0f));
    if (moveX == 0 && moveY == 0) return;
    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dx = moveX;
    input.mi.dy = moveY;
    input.mi.dwFlags = MOUSEEVENTF_MOVE;
    SendInput(1, &input, sizeof(input));
}

void FullScanWorker() {
    using clock = std::chrono::steady_clock;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_IDLE);
    constexpr auto scanInterval = std::chrono::milliseconds(2500);
    synergylog::Write(nullptr, L"SynergyOverlay.log",
        "External full scan worker started interval_ms=%llu priority=idle render_worker_separate=1",
        static_cast<unsigned long long>(scanInterval.count()));
    auto nextScan = clock::now();

    while (!g_scanWorkerStop.load(std::memory_order_acquire)) {
        if (g_workerPaused.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            nextScan = clock::now() + scanInterval;
            continue;
        }

        const auto scanStart = clock::now();
        ScanStats freshStats{};
        auto freshEntities = ScanNpcEntities(g_process, g_config, g_showFriendlyNpc.load(), freshStats);
        const auto scanEnd = clock::now();
        const double scanMs = std::chrono::duration<double, std::milli>(scanEnd - scanStart).count();
        freshStats.scanDurationMs = scanMs;

        if (freshStats.scanComplete) {
            auto nextCache = std::make_shared<const std::vector<CachedNpc>>(std::move(freshEntities));
            const auto swapStart = clock::now();
            g_cachedEntities.Publish(std::move(nextCache));
            const double swapMs = std::chrono::duration<double, std::milli>(clock::now() - swapStart).count();
            if (swapMs > 2.0) WriteSpikeLog(L"cache_swap", swapMs, L"atomic_immutable_snapshot_publish");
            g_fullScanStats.store(freshStats, std::memory_order_release);
        } else if (!g_cachedEntities.Read()) {
            g_fullScanStats.store(freshStats, std::memory_order_release);
        }

        if (scanMs > 2.0) WriteSpikeLog(L"full_scan", scanMs, L"complete_scan");
        if (freshStats.scanEntityListMs > 2.0)
            WriteSpikeLog(L"full_scan", freshStats.scanEntityListMs, L"entity_list_read");
        if (freshStats.scanMetadataMs > 2.0)
            WriteSpikeLog(L"full_scan", freshStats.scanMetadataMs, L"clientclass_recvtable");
        if (freshStats.scanClassificationMs > 2.0)
            WriteSpikeLog(L"full_scan", freshStats.scanClassificationMs, L"entity_classification");

        nextScan += scanInterval;
        if (nextScan <= scanEnd) nextScan = scanEnd + scanInterval;
        std::this_thread::sleep_until(nextScan);
    }
}

void OverlayWorker() {
    using clock = std::chrono::steady_clock;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    auto nextFrame = clock::now();
    auto metricsWindowStart = nextFrame;
    auto previousTickStart = nextFrame;
    std::uint64_t matrixTicks = 0;
    std::uint64_t markerTicks = 0;
    std::uint64_t skippedFrames = 0;
    double matrixRate = 0.0;
    double markerRate = 0.0;
    double maxTickMs = 0.0;
    bool wasPaused = false;

    while (!g_workerStop.load(std::memory_order_acquire)) {
        if (g_workerPaused.load(std::memory_order_acquire)) {
            if (!wasPaused) {
                PublishSnapshot({}, ScanStats{});
                wasPaused = true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            nextFrame = clock::now() + std::chrono::milliseconds(4);
            continue;
        }

        if (wasPaused) {
            metricsWindowStart = clock::now();
            previousTickStart = metricsWindowStart;
            matrixTicks = 0;
            markerTicks = 0;
            matrixRate = 0.0;
            markerRate = 0.0;
            wasPaused = false;
        }

        const auto tickStart = clock::now();
        UpdateExternalBhop();
        float matrix[16]{};
        MatrixDiagnostics matrixDiagnostics{};
        const auto matrixStart = clock::now();
        const bool matrixValid = ReadWorldToScreenMatrix(g_process, g_config, matrix, &matrixDiagnostics);
        const auto matrixEnd = clock::now();
        const double matrixMs = std::chrono::duration<double, std::milli>(matrixEnd - matrixStart).count();
        if (matrixValid) ++matrixTicks;

        const auto cached = g_cachedEntities.Read();
        ScanStats scanStats = g_fullScanStats.load(std::memory_order_acquire);
        std::vector<EntityMarker> markers;
        double npcReadMs = 0.0;
        double projectionMs = 0.0;

        if (matrixValid && cached && !cached->empty()) {
            const int width = g_overlayWidth.load(std::memory_order_acquire);
            const int height = g_overlayHeight.load(std::memory_order_acquire);
            if (width > 0 && height > 0) {
                const auto npcReadStart = clock::now();
                const auto snapshots = ReadCachedNpcSnapshots(g_process, g_config, *cached, scanStats);
                const auto npcReadEnd = clock::now();
                npcReadMs = std::chrono::duration<double, std::milli>(npcReadEnd - npcReadStart).count();

                const auto projectionStart = clock::now();
                markers = ProjectNpcMarkers(snapshots, matrix, width, height, g_maxDistance.load());
                UpdateExternalAim(markers, width, height);
                const auto projectionEnd = clock::now();
                projectionMs = std::chrono::duration<double, std::milli>(projectionEnd - projectionStart).count();
                ++markerTicks;
                scanStats.matrixValid = true;
                scanStats.projectedEntities = static_cast<std::int32_t>(markers.size());
                scanStats.matrixAgeMs = std::chrono::duration<double, std::milli>(projectionEnd - matrixEnd).count();
                scanStats.drawAgeMs = std::chrono::duration<double, std::milli>(projectionEnd - tickStart).count();
            } else {
                scanStats.matrixValid = true;
                scanStats.projectedEntities = 0;
                scanStats.validEntities = 0;
            }
        } else {
            scanStats.matrixValid = matrixValid;
            scanStats.projectedEntities = 0;
            if (!cached || cached->empty()) scanStats.validEntities = 0;
            scanStats.matrixAgeMs = 0.0;
            scanStats.drawAgeMs = 0.0;
        }

        const auto tickEnd = clock::now();
        const double tickMs = std::chrono::duration<double, std::milli>(tickEnd - tickStart).count();
        maxTickMs = std::max(maxTickMs, tickMs);
        scanStats.matrixTicksPerSecond = matrixRate;
        scanStats.markerTicksPerSecond = markerRate;
        scanStats.frameTimeMs = std::chrono::duration<double, std::milli>(tickStart - previousTickStart).count();
        scanStats.matrixDurationMs = matrixMs;
        scanStats.npcReadDurationMs = npcReadMs;
        scanStats.maxTickMs = maxTickMs;
        scanStats.skippedFrames = skippedFrames;
        scanStats.windowUpdateMs = g_windowUpdateMs.load(std::memory_order_acquire);
        scanStats.spikeOperation = 0;

        if (tickMs > 2.0) {
            if (matrixMs >= npcReadMs && matrixMs >= projectionMs) {
                scanStats.spikeOperation = 2;
                WriteSpikeLog(L"matrix_read", matrixMs);
            } else if (npcReadMs >= projectionMs) {
                scanStats.spikeOperation = 3;
                WriteSpikeLog(L"npc_read", npcReadMs);
            } else {
                scanStats.spikeOperation = 4;
                WriteSpikeLog(L"projection", projectionMs);
            }
        }

        previousTickStart = tickStart;
        PublishSnapshot(std::move(markers), scanStats);
        const auto metricsNow = clock::now();
        const double metricsSeconds = std::chrono::duration<double>(metricsNow - metricsWindowStart).count();
        if (metricsSeconds >= 1.0) {
            matrixRate = static_cast<double>(matrixTicks) / metricsSeconds;
            markerRate = static_cast<double>(markerTicks) / metricsSeconds;
            matrixTicks = 0;
            markerTicks = 0;
            metricsWindowStart = metricsNow;
        }

        nextFrame += std::chrono::milliseconds(4);
        if (nextFrame <= tickEnd) {
            const auto lateMs = std::chrono::duration_cast<std::chrono::milliseconds>(tickEnd - nextFrame).count();
            skippedFrames += static_cast<std::uint64_t>(1 + std::max<std::int64_t>(0, lateMs / 4));
            nextFrame = tickEnd + std::chrono::milliseconds(4);
        }
        std::this_thread::sleep_until(nextFrame);
    }
}
void StartWorker() {
    if (g_overlayRunning || !g_process.handle) return;

    PublishSnapshot({}, ScanStats{});
    g_cachedEntities.Publish(std::make_shared<const std::vector<CachedNpc>>());
    g_fullScanStats.store(ScanStats{}, std::memory_order_release);

    g_overlayRunning = true;
    g_overlayVisible = true;
    g_workerStop.store(false);
    g_scanWorkerStop.store(false);
    g_workerPaused.store(false);
    g_scanWorker = std::thread(FullScanWorker);
    g_worker = std::thread(OverlayWorker);
    SetOverlayStatus();
}

void StopWorker() {
    g_workerStop.store(true, std::memory_order_release);
    g_scanWorkerStop.store(true, std::memory_order_release);
    if (g_scanWorker.joinable()) g_scanWorker.join();
    if (g_worker.joinable()) g_worker.join();
    g_overlayRunning = false;

    PublishSnapshot({}, ScanStats{});
    g_cachedEntities.Publish(std::make_shared<const std::vector<CachedNpc>>());
    g_fullScanStats.store(ScanStats{}, std::memory_order_release);

    g_lastScanStatus.clear();
    if (g_overlayWindow) PublishRenderFrame(RECT{}, false);
    SetOverlayStatus();
    SetWindowTextW(g_scanStatus, L"NPC scan: idle");
}

void DetachGame(const wchar_t* reason) {
    StopWorker();
    if (g_overlayWindow) PublishRenderFrame(RECT{}, false);
    CloseProcess(g_process);
    g_gameWasForeground = false;
    g_internalLoaded = false;
    g_internalReady = false;
    g_overlayWidth.store(0);
    g_overlayHeight.store(0);
    SetWindowTextW(g_gameStatus, reason);
    SetWindowTextW(g_offsetStatus, L"Waiting for Synergy process and game DLLs");
}

void AutoAttachGame() {
    if (g_process.handle || !g_offsetsReady) return;

    const auto now = std::chrono::steady_clock::now();
    if (now < g_nextAttachTry) return;
    g_nextAttachTry = now + std::chrono::milliseconds(750);

    if (!AttachProcess(g_process, g_config)) {
        SetWindowTextW(g_gameStatus, L"Searching for Synergy...");
        UpdateInternalUi(false);
        return;
    }

    if (!g_process.layoutValidated) {
        CloseProcess(g_process);
        SetWindowTextW(g_gameStatus, L"Synergy found, but this DLL build is unsupported");
        UpdateInternalUi(false);
        return;
    }

    wchar_t text[160]{};
    swprintf_s(text, L"Synergy attached | PID %lu", g_process.processId);
    SetWindowTextW(g_gameStatus, text);
    SetWindowTextW(g_offsetStatus, L"Client/engine layout verified | waiting for an active game view");
    if (!g_internalMode) StartWorker();
    UpdateInternalUi(true);
}

void ToggleOverlay() {
    if (g_internalMode) {
        g_internalVisible = !g_internalVisible;
        SaveConfigValue("internal_visible", g_internalVisible ? "true" : "false");
        PublishInternalSettings();
        SetOverlayStatus();
        UpdateInternalUi(false);
        return;
    }
    if (!g_overlayRunning) return;
    g_overlayVisible = !g_overlayVisible;
    SetOverlayStatus();
}

void RegisterSelectedHotkey() {
    UnregisterHotKey(g_mainWindow, HOTKEY_ID);
    const int selection = static_cast<int>(SendMessageW(g_hotkeyCombo, CB_GETCURSEL, 0, 0));
    g_hotkey = selection == 1 ? VK_INSERT : VK_F8;
    g_config.hotkey = static_cast<std::int32_t>(g_hotkey);
    SaveConfigValue("hotkey", std::to_string(g_hotkey));
    PublishInternalSettings();

    if (!RegisterHotKey(g_mainWindow, HOTKEY_ID, MOD_NOREPEAT, g_hotkey)) {
        SetWindowTextW(g_overlayStatus, L"Hotkey registration failed");
        return;
    }

    SetOverlayStatus();
}

void UpdateInternalUi(bool pollModule) {
    if (pollModule && g_process.processId != 0) {
        g_internalLoaded = IsInternalLoaded(g_process.processId);
        if (!g_internalLoaded) g_internalReady = false;
    }

    InternalDiagnostics diagnostics{};
    const bool diagnosticsAvailable = g_internalLoaded &&
        GetInternalDiagnostics(g_process.processId, diagnostics);
    if (diagnosticsAvailable) g_internalReady = diagnostics.hookInstalled != 0 &&
        (diagnostics.presentCalls != 0 || diagnostics.endSceneCalls != 0);

    const bool gameFound = g_process.handle && g_process.processId != 0;
    if (g_injectButton) EnableWindow(g_injectButton,
        g_internalMode && gameFound && !g_internalLoaded && !g_injecting.load(std::memory_order_acquire));
    if (g_unloadButton) EnableWindow(g_unloadButton, g_internalMode && gameFound && g_internalLoaded);

    if (g_internalStatus) {
        const std::wstring game = gameFound ? L"Game: detected" : L"Game: not detected";
        const std::wstring module = !g_internalLoaded ? L"Internal: unloaded" :
            (!diagnosticsAvailable ? L"Internal: diagnostics unavailable" :
            (!diagnostics.hookInstalled ? L"Internal: unhooked" :
            (diagnostics.presentCalls == 0 && diagnostics.endSceneCalls == 0 ?
                L"Internal: hooks installed / waiting for game callbacks" : L"Internal: callbacks active")));
        std::wstring status = game + L" | " + module;

        if (g_internalLoaded) {
            if (diagnosticsAvailable) {
                wchar_t details[768]{};
                const wchar_t* d3d9ex = diagnostics.d3d9exDetected ? L"yes" : L"no";
                const wchar_t* matrix = diagnostics.matrixValid ? L"valid" : L"invalid";
                const wchar_t* lastError = L"none";
                if (diagnostics.lastError >= 100) {
                    const DWORD stage = diagnostics.lastError - 100;
                    switch (stage) {
                        case 1: lastError = L"process/engine base"; break;
                        case 2: lastError = L"engineViewRoot RVA read"; break;
                        case 3: lastError = L"view object vtable"; break;
                        case 4: lastError = L"view vtable method read"; break;
                        case 5: lastError = L"view vtable signature mismatch"; break;
                        case 6: lastError = L"viewCount/viewArray RVA"; break;
                        case 7: lastError = L"matrix contents invalid"; break;
                        default: lastError = L"matrix error"; break;
                    }
                } else if (diagnostics.lastError == 11) lastError = L"self attach failed";
                else if (diagnostics.lastError == 20) lastError = L"entity scan incomplete";
                else if (diagnostics.lastError == 30) lastError = L"game window client area";
                else if (diagnostics.lastError == 31) lastError = L"game window not found";
                else if (diagnostics.lastError == 90) lastError = L"hook restore failed";
                else if (diagnostics.lastError == 1) lastError = L"d3d9.dll not found";
                else if (diagnostics.lastError == 2) lastError = L"D3D9 factory hook failed";
                else if (diagnostics.lastError == 3) lastError = L"factory ready; waiting for a device hook";

                swprintf_s(details,
                    L"Present %lu | EndScene %lu | Devices %lu | D3D9Ex %s | Reset %lu\nView %s @ 0x%08lX | engine RVA 0x%08lX\nEntities %lu | scan %s | stage %lu | lost %lu\nError: %s (%lu)\nRoot RVA 0x%08lX | check +0x%lX | expected 0x%08lX\nCount +0x%lX | array +0x%lX | matrix +0x%lX",
                    static_cast<unsigned long>(diagnostics.presentCalls),
                    static_cast<unsigned long>(diagnostics.endSceneCalls),
                    static_cast<unsigned long>(diagnostics.deviceCreated), d3d9ex,
                    static_cast<unsigned long>(diagnostics.resetCalls), matrix,
                    static_cast<unsigned long>(diagnostics.matrixAddress),
                    static_cast<unsigned long>(diagnostics.matrixRva),
                    static_cast<unsigned long>(diagnostics.entityCount),
                    diagnostics.scanComplete ? L"complete" : L"pending",
                    static_cast<unsigned long>(diagnostics.matrixFailureStage),
                    static_cast<unsigned long>(diagnostics.deviceLost),
                    lastError, static_cast<unsigned long>(diagnostics.lastError),
                    static_cast<unsigned long>(diagnostics.engineViewRootRva),
                    static_cast<unsigned long>(diagnostics.viewRootCheckOffset),
                    static_cast<unsigned long>(diagnostics.viewRootExpectedMethodRva),
                    static_cast<unsigned long>(diagnostics.viewCountOffset),
                    static_cast<unsigned long>(diagnostics.viewArrayPointerOffset),
                    static_cast<unsigned long>(diagnostics.viewSingleMatrixOffset));
                wchar_t hookDetails[320]{};
                swprintf_s(hookDetails,
                    L"\nhooked_present=%lu hooked_endscene=%lu hooked_presentex=%lu device_vtable=0x%08lX\npresent_calls=%lu endscene_calls=%lu markers_drawn=%lu\nm_fFlags=0x%08lX view_offset_z=0x%08lX local_player=%lu entity_list=0x%08lX",
                    static_cast<unsigned long>(diagnostics.hookedPresent),
                    static_cast<unsigned long>(diagnostics.hookedEndScene),
                    static_cast<unsigned long>(diagnostics.hookedPresentEx),
                    static_cast<unsigned long>(diagnostics.deviceVtable),
                    static_cast<unsigned long>(diagnostics.presentCalls),
                    static_cast<unsigned long>(diagnostics.endSceneCalls),
                    static_cast<unsigned long>(diagnostics.markersDrawn),
                    static_cast<unsigned long>(diagnostics.playerFlagsOffset),
                    static_cast<unsigned long>(diagnostics.playerViewOffsetZOffset),
                    static_cast<unsigned long>(diagnostics.localPlayerIndex),
                    static_cast<unsigned long>(diagnostics.entityList));
                status += L"\n";
                status += details;
                status += hookDetails;
            } else {
                status += L"\nInternal diagnostics are not available";
            }
        }
        SetWindowTextW(g_internalStatus, status.c_str());
    }
}

void SelectRenderMode(int selection) {
    const bool nextInternal = selection == 1;
    if (g_internalMode == nextInternal) {
        UpdateInternalUi(true);
        return;
    }

    g_internalMode = nextInternal;
    g_config.renderMode = nextInternal ? 1 : 0;
    SaveConfigValue("render_mode", nextInternal ? "1" : "0");

    if (g_internalMode) {
        g_workerPaused.store(true, std::memory_order_release);
        StopWorker();
        g_internalVisible = true;
        g_config.internalVisible = true;
        SaveConfigValue("internal_visible", "true");
        PublishInternalSettings();
    } else {
        g_internalVisible = false;
        g_config.internalVisible = false;
        SaveConfigValue("internal_visible", "false");
        PublishInternalSettings();
        if (g_process.handle) StartWorker();
    }

    SetOverlayStatus();
    UpdateInternalUi(true);
    UpdateOverlay();
}

struct InjectTask {
    HWND window = nullptr;
    DWORD processId = 0;
    std::wstring dllPath;
};

DWORD WINAPI InjectThreadProc(LPVOID parameter) {
    std::unique_ptr<InjectTask> task(static_cast<InjectTask*>(parameter));
    const bool started = InjectInternal(task->processId, task->dllPath);
    const bool loaded = IsInternalLoaded(task->processId);
    PostMessageW(task->window, WM_INJECT_FINISHED, started ? 1 : 0, loaded ? 1 : 0);
    return 0;
}

void InjectInternalModule() {
    if (!g_internalMode) return;
    if (g_injecting.exchange(true, std::memory_order_acq_rel)) return;
    if (!g_process.processId) {
        g_injecting.store(false, std::memory_order_release);
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "Inject rejected: Synergy process is not attached");
        if (g_internalStatus) SetWindowTextW(g_internalStatus,
            L"Synergy process is not attached; see SynergyOverlay.log");
        return;
    }
    if (g_internalDllPath.empty() || !std::filesystem::exists(g_internalDllPath)) {
        g_injecting.store(false, std::memory_order_release);
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "Inject rejected: SynergyInternal.dll is missing path=%ls", g_internalDllPath.c_str());
        if (g_internalStatus) SetWindowTextW(g_internalStatus,
            L"SynergyInternal.dll was not found beside the executable");
        return;
    }

    auto* task = new (std::nothrow) InjectTask{g_mainWindow, g_process.processId, g_internalDllPath};
    if (!task) {
        g_injecting.store(false, std::memory_order_release);
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "Inject failed: worker context allocation failed");
        return;
    }

    EnableWindow(g_injectButton, FALSE);
    if (g_internalStatus) SetWindowTextW(g_internalStatus, L"Injecting Internal module...");
    synergylog::Write(nullptr, L"SynergyOverlay.log",
        "Inject queued pid=%lu dll=%ls", task->processId, task->dllPath.c_str());
    HANDLE thread = CreateThread(nullptr, 0, InjectThreadProc, task, 0, nullptr);
    if (!thread) {
        const DWORD error = GetLastError();
        delete task;
        g_injecting.store(false, std::memory_order_release);
        EnableWindow(g_injectButton, TRUE);
        synergylog::Write(nullptr, L"SynergyOverlay.log",
            "CreateThread inject worker failed error=%lu", error);
        if (g_internalStatus) SetWindowTextW(g_internalStatus,
            L"Unable to start inject worker; see SynergyOverlay.log");
        return;
    }
    CloseHandle(thread);
}

void UnloadInternalModule() {
    if (!g_process.processId || g_internalDllPath.empty()) return;
    const bool unloaded = UnloadInternal(g_process.processId, g_internalDllPath);
    g_internalLoaded = IsInternalLoaded(g_process.processId);
    g_internalReady = false;
    UpdateInternalUi(false);
    if (!unloaded && g_internalStatus) {
        SetWindowTextW(g_internalStatus, L"Internal module unload failed; check the game state");
    }
}

enum class PauseState {
    Active,
    GameMinimized,
    OtherApplication
};

PauseState GetPauseState() {
    if (!g_process.gameWindow || !IsWindow(g_process.gameWindow)) return PauseState::OtherApplication;
    if (IsIconic(g_process.gameWindow)) return PauseState::GameMinimized;

    const HWND foreground = GetForegroundWindow();
    if (!foreground) return PauseState::OtherApplication;

    DWORD foregroundProcessId = 0;
    GetWindowThreadProcessId(foreground, &foregroundProcessId);
    if (foregroundProcessId == g_process.processId) return PauseState::Active;

    const HWND foregroundRoot = GetAncestor(foreground, GA_ROOT);
    if (foregroundRoot == g_mainWindow || foreground == g_mainWindow) return PauseState::Active;
    return PauseState::OtherApplication;
}

void UpdateOverlay() {
    if (!g_process.handle) {
        AutoAttachGame();
        return;
    }

    DWORD exitCode = 0;
    if (!GetExitCodeProcess(g_process.handle, &exitCode) || exitCode != STILL_ACTIVE) {
        DetachGame(L"Synergy process ended");
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    if ((!g_process.gameWindow || !IsWindow(g_process.gameWindow)) && now >= g_nextWindowRefresh) {
        g_nextWindowRefresh = now + std::chrono::milliseconds(500);
        g_process.gameWindow = FindSynergyWindow(g_process.processId);
    }

    if (now >= g_nextInternalPoll) {
        g_nextInternalPoll = now + std::chrono::milliseconds(500);
        UpdateInternalUi(true);
    }

    if (g_internalMode) {
        g_workerPaused.store(true, std::memory_order_release);
        if (g_overlayWindow) PublishRenderFrame(RECT{}, false);
        SetWindowTextW(g_offsetStatus, L"Internal mode selected");
        SetWindowTextW(g_scanStatus, L"Internal runtime diagnostics are shown in the Internal status panel");
        return;
    }

    const PauseState pauseState = GetPauseState();
    const bool gameForeground = pauseState == PauseState::Active;
    g_workerPaused.store(!gameForeground);

    if (!gameForeground) {
        g_overlayWidth.store(0);
        g_overlayHeight.store(0);
        if (g_overlayWindow) PublishRenderFrame(RECT{}, false);

        if (pauseState == PauseState::GameMinimized) {
            SetWindowTextW(g_offsetStatus, L"Paused: game minimized");
        } else {
            SetWindowTextW(g_offsetStatus, L"Paused: other app active");
        }
        g_gameWasForeground = false;
        SetScanStatus(g_latestStats.load(std::memory_order_acquire));
        return;
    }

    if (!g_gameWasForeground) {
        SetWindowTextW(g_offsetStatus, L"Overlay active");
        g_gameWasForeground = true;
    }

    RECT client{};
    if (!GetClientRect(g_process.gameWindow, &client)) return;

    POINT topLeft{client.left, client.top};
    POINT bottomRight{client.right, client.bottom};
    if (!ClientToScreen(g_process.gameWindow, &topLeft) || !ClientToScreen(g_process.gameWindow, &bottomRight)) return;

    RECT screenBounds{topLeft.x, topLeft.y, bottomRight.x, bottomRight.y};
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    g_overlayWidth.store(width);
    g_overlayHeight.store(height);

    const ScanStats stats = g_latestStats.load(std::memory_order_acquire);
    const bool show = g_overlayVisible && stats.matrixValid &&
        (stats.projectedEntities > 0 || g_showFovCircle.load(std::memory_order_acquire));
    if (show && !g_overlayWindow) {
        if (!CreateOverlayWindow(g_instance, g_overlayWindow)) {
            SetWindowTextW(g_offsetStatus, L"Unable to create the transparent game overlay");
            return;
        }
        StartRenderThread();
    }

    if (g_overlayWindow) PublishRenderFrame(screenBounds, show);

    SetWindowTextW(g_offsetStatus, L"Overlay active");
    SetScanStatus(stats);
}

void CreateControls(HWND window) {
    CreateWindowExW(0, L"STATIC", L"Synergy NPC Overlay", WS_CHILD | WS_VISIBLE, 22, 18, 460, 30, window, nullptr, g_instance, nullptr);
    g_gameStatus = CreateWindowExW(0, L"STATIC", L"Searching for Synergy...", WS_CHILD | WS_VISIBLE, 24, 58, 820, 24, window, nullptr, g_instance, nullptr);
    g_offsetStatus = CreateWindowExW(0, L"STATIC", L"Waiting for Synergy process and game DLLs", WS_CHILD | WS_VISIBLE, 24, 84, 820, 24, window, nullptr, g_instance, nullptr);
    g_overlayStatus = CreateWindowExW(0, L"STATIC", L"Mode: External", WS_CHILD | WS_VISIBLE, 24, 110, 820, 24, window, nullptr, g_instance, nullptr);
    g_scanStatus = CreateWindowExW(0, L"STATIC", L"NPC scan: waiting for a game view", WS_CHILD | WS_VISIBLE, 24, 138, 820, 66, window, nullptr, g_instance, nullptr);

    CreateWindowExW(0, L"STATIC", L"Render mode:", WS_CHILD | WS_VISIBLE, 24, 220, 110, 24, window, nullptr, g_instance, nullptr);
    g_renderModeCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
        140, 214, 150, 110, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_RENDER_MODE)), g_instance, nullptr);
    SendMessageW(g_renderModeCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"External"));
    SendMessageW(g_renderModeCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Internal"));
    SendMessageW(g_renderModeCombo, CB_SETCURSEL, g_internalMode ? 1 : 0, 0);

    g_injectButton = CreateWindowExW(0, L"BUTTON", L"Inject Internal", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        312, 214, 140, 30, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_INJECT_INTERNAL)), g_instance, nullptr);
    g_unloadButton = CreateWindowExW(0, L"BUTTON", L"Unload Internal", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        464, 214, 140, 30, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_UNLOAD_INTERNAL)), g_instance, nullptr);
    g_internalStatus = CreateWindowExW(0, L"STATIC", L"Game: not detected | Internal module: not loaded",
        WS_CHILD | WS_VISIBLE, 24, 248, 810, 128, window, nullptr, g_instance, nullptr);

    CreateWindowExW(0, L"STATIC", L"Toggle hotkey:", WS_CHILD | WS_VISIBLE, 24, 386, 110, 24, window, nullptr, g_instance, nullptr);
    g_hotkeyCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
        140, 380, 120, 100, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_HOTKEY)), g_instance, nullptr);
    SendMessageW(g_hotkeyCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"F8"));
    SendMessageW(g_hotkeyCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Insert"));
    SendMessageW(g_hotkeyCombo, CB_SETCURSEL, g_hotkey == VK_INSERT ? 1 : 0, 0);

    g_friendlyCheck = CreateWindowExW(0, L"BUTTON", L"Show friendly / neutral NPCs", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
        312, 382, 290, 26, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_FRIENDLY)), g_instance, nullptr);
    SendMessageW(g_friendlyCheck, BM_SETCHECK, g_showFriendlyNpc.load() ? BST_CHECKED : BST_UNCHECKED, 0);

    CreateWindowExW(0, L"STATIC", L"Max distance:", WS_CHILD | WS_VISIBLE, 24, 432, 110, 24, window, nullptr, g_instance, nullptr);
    g_distanceSlider = CreateWindowExW(0, TRACKBAR_CLASSW, L"", WS_CHILD | WS_VISIBLE | TBS_AUTOTICKS | TBS_HORZ,
        140, 422, 360, 36, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_DISTANCE_SLIDER)), g_instance, nullptr);
    SendMessageW(g_distanceSlider, TBM_SETRANGE, TRUE, MAKELONG(0, 200));
    SendMessageW(g_distanceSlider, TBM_SETTICFREQ, 10, 0);
    SendMessageW(g_distanceSlider, TBM_SETPOS, TRUE,
        static_cast<LPARAM>(std::clamp(static_cast<int>(std::lround(g_maxDistance.load() / 100.0f)), 0, 200)));
    g_distanceValue = CreateWindowExW(0, L"STATIC", L"5000 units", WS_CHILD | WS_VISIBLE | SS_RIGHT,
        510, 428, 110, 24, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_DISTANCE_VALUE)), g_instance, nullptr);
    UpdateDistanceValue();

    CreateWindowExW(0, L"STATIC", L"Box style:", WS_CHILD | WS_VISIBLE, 24, 482, 110, 24, window, nullptr, g_instance, nullptr);
    g_boxStyleCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
        140, 476, 160, 100, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_BOX_STYLE)), g_instance, nullptr);
    SendMessageW(g_boxStyleCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"2D box"));
    SendMessageW(g_boxStyleCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"3D box"));
    SendMessageW(g_boxStyleCombo, CB_SETCURSEL, g_boxStyleSelection.load(), 0);

    g_autoBhopCheck = CreateWindowExW(0, L"BUTTON", L"Auto Bhop (Space)", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
        24, 526, 230, 26, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_AUTO_BHOP)), g_instance, nullptr);
    SendMessageW(g_autoBhopCheck, BM_SETCHECK, g_autoBhop.load() ? BST_CHECKED : BST_UNCHECKED, 0);

    g_aimbotCheck = CreateWindowExW(0, L"BUTTON", L"Aimbot", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
        24, 556, 180, 26, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_AIMBOT)), g_instance, nullptr);
    SendMessageW(g_aimbotCheck, BM_SETCHECK, g_aimbotEnabled.load() ? BST_CHECKED : BST_UNCHECKED, 0);

    g_showFovCircleCheck = CreateWindowExW(0, L"BUTTON", L"Show FOV circle", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
        250, 556, 210, 26, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_SHOW_FOV)), g_instance, nullptr);
    SendMessageW(g_showFovCircleCheck, BM_SETCHECK, g_showFovCircle.load() ? BST_CHECKED : BST_UNCHECKED, 0);

    CreateWindowExW(0, L"STATIC", L"Aim FOV:", WS_CHILD | WS_VISIBLE, 24, 590, 110, 24, window, nullptr, g_instance, nullptr);
    g_aimFovSlider = CreateWindowExW(0, TRACKBAR_CLASSW, L"", WS_CHILD | WS_VISIBLE | TBS_AUTOTICKS | TBS_HORZ,
        140, 582, 360, 36, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_AIM_FOV)), g_instance, nullptr);
    SendMessageW(g_aimFovSlider, TBM_SETRANGE, TRUE, MAKELONG(0, 180));
    SendMessageW(g_aimFovSlider, TBM_SETTICFREQ, 15, 0);
    SendMessageW(g_aimFovSlider, TBM_SETPOS, TRUE,
        static_cast<LPARAM>(std::clamp(static_cast<int>(std::lround(g_aimFov.load())), 0, 180)));
    g_aimFovValue = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_RIGHT,
        510, 588, 110, 24, window, nullptr, g_instance, nullptr);
    const std::wstring aimFovText = std::to_wstring(static_cast<int>(std::lround(g_aimFov.load()))) + L"°";
    SetWindowTextW(g_aimFovValue, aimFovText.c_str());

    CreateWindowExW(0, L"STATIC", L"Target:", WS_CHILD | WS_VISIBLE, 24, 636, 90, 24, window, nullptr, g_instance, nullptr);
    g_aimTargetCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
        140, 630, 170, 100, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_AIM_TARGET)), g_instance, nullptr);
    SendMessageW(g_aimTargetCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Head (bounds estimate)"));
    SendMessageW(g_aimTargetCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Chest"));
    SendMessageW(g_aimTargetCombo, CB_SETCURSEL, g_aimTarget.load(), 0);

    CreateWindowExW(0, L"STATIC", L"Activation:", WS_CHILD | WS_VISIBLE, 350, 636, 90, 24, window, nullptr, g_instance, nullptr);
    g_aimActivationCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
        440, 630, 180, 100, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_AIM_ACTIVATION)), g_instance, nullptr);
    SendMessageW(g_aimActivationCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Hold left mouse"));
    SendMessageW(g_aimActivationCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Always"));
    SendMessageW(g_aimActivationCombo, CB_SETCURSEL, g_aimOnFire.load() ? 0 : 1, 0);

    CreateWindowExW(0, L"STATIC", L"External aim uses screen movement; Internal aim uses Source view-angle interface. Intended for local/co-op PvE.",
        WS_CHILD | WS_VISIBLE, 24, 680, 800, 32, window, nullptr, g_instance, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Exit", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        760, 744, 85, 32, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_EXIT)), g_instance, nullptr);

    UpdateInternalUi(false);
    SetOverlayStatus();
}

LRESULT CALLBACK MainProcedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_INJECT_FINISHED) {
        g_injecting.store(false, std::memory_order_release);
        g_internalReady = false;
        g_internalLoaded = lParam != 0;
        UpdateInternalUi(false);
        if (!g_internalLoaded && g_internalStatus) {
            SetWindowTextW(g_internalStatus, L"Injection failed or timed out; see SynergyOverlay.log");
        } else if (wParam == 0 && g_internalStatus) {
            SetWindowTextW(g_internalStatus, L"Internal module loaded, but startup failed; see SynergyInternal.log");
        } else if (g_internalLoaded && g_internalStatus) {
            SetWindowTextW(g_internalStatus, L"Internal started; waiting for D3D callbacks. See SynergyInternal.log");
        }
        return 0;
    }

    if (message == WM_CREATE) {
        CreateControls(window);
        RegisterHotKey(window, HOTKEY_ID, MOD_NOREPEAT, g_hotkey);
        SetTimer(window, ID_TIMER, 8, nullptr);
        return 0;
    }

    if (message == WM_COMMAND) {
        const int identifier = LOWORD(wParam);
        if (identifier == ID_EXIT && HIWORD(wParam) == BN_CLICKED) DestroyWindow(window);
        if (identifier == ID_RENDER_MODE && HIWORD(wParam) == CBN_SELCHANGE) {
            SelectRenderMode(static_cast<int>(SendMessageW(g_renderModeCombo, CB_GETCURSEL, 0, 0)));
        }
        if (identifier == ID_INJECT_INTERNAL && HIWORD(wParam) == BN_CLICKED) InjectInternalModule();
        if (identifier == ID_UNLOAD_INTERNAL && HIWORD(wParam) == BN_CLICKED) UnloadInternalModule();
        if (identifier == ID_HOTKEY && HIWORD(wParam) == CBN_SELCHANGE) RegisterSelectedHotkey();
        if (identifier == ID_FRIENDLY && HIWORD(wParam) == BN_CLICKED) {
            const bool enabled = SendMessageW(g_friendlyCheck, BM_GETCHECK, 0, 0) == BST_CHECKED;
            g_showFriendlyNpc.store(enabled);
            g_config.showFriendlyNpc = enabled;
            SaveConfigValue("show_friendly", enabled ? "true" : "false");
            PublishInternalSettings();
            SetOverlayStatus();
        }
        if (identifier == ID_BOX_STYLE && HIWORD(wParam) == CBN_SELCHANGE) {
            const int style = static_cast<int>(SendMessageW(g_boxStyleCombo, CB_GETCURSEL, 0, 0));
            g_boxStyleSelection.store(style);
            g_config.boxStyle = style;
            SaveConfigValue("box_style", std::to_string(style));
            PublishInternalSettings();
            SetOverlayStatus();
        }
        if (identifier == ID_AUTO_BHOP && HIWORD(wParam) == BN_CLICKED) {
            const bool enabled = SendMessageW(g_autoBhopCheck, BM_GETCHECK, 0, 0) == BST_CHECKED;
            g_autoBhop.store(enabled);
            g_config.autoBhop = enabled;
            SaveConfigValue("auto_bhop", enabled ? "true" : "false");
            PublishInternalSettings();
            SetOverlayStatus();
        }
        if (identifier == ID_AIMBOT && HIWORD(wParam) == BN_CLICKED) {
            const bool enabled = SendMessageW(g_aimbotCheck, BM_GETCHECK, 0, 0) == BST_CHECKED;
            g_aimbotEnabled.store(enabled);
            g_config.aimbotEnabled = enabled;
            SaveConfigValue("aimbot_enabled", enabled ? "true" : "false");
            PublishInternalSettings();
            SetOverlayStatus();
        }
        if (identifier == ID_SHOW_FOV && HIWORD(wParam) == BN_CLICKED) {
            const bool enabled = SendMessageW(g_showFovCircleCheck, BM_GETCHECK, 0, 0) == BST_CHECKED;
            g_showFovCircle.store(enabled);
            g_config.showFovCircle = enabled;
            SaveConfigValue("show_fov_circle", enabled ? "true" : "false");
            PublishInternalSettings();
        }
        if (identifier == ID_AIM_TARGET && HIWORD(wParam) == CBN_SELCHANGE) {
            const int target = std::clamp(static_cast<int>(SendMessageW(g_aimTargetCombo, CB_GETCURSEL, 0, 0)), 0, 1);
            g_aimTarget.store(target);
            g_config.aimTarget = target;
            SaveConfigValue("aim_target", std::to_string(target));
            PublishInternalSettings();
        }
        if (identifier == ID_AIM_ACTIVATION && HIWORD(wParam) == CBN_SELCHANGE) {
            const bool onFire = SendMessageW(g_aimActivationCombo, CB_GETCURSEL, 0, 0) == 0;
            g_aimOnFire.store(onFire);
            g_config.aimOnFire = onFire;
            SaveConfigValue("aim_on_fire", onFire ? "true" : "false");
            PublishInternalSettings();
        }
        return 0;
    }

    if (message == WM_HSCROLL && reinterpret_cast<HWND>(lParam) == g_distanceSlider) {
        const int code = LOWORD(wParam);
        UpdateDistanceFromControl(code == TB_ENDTRACK || code == TB_THUMBPOSITION);
        return 0;
    }
    if (message == WM_HSCROLL && reinterpret_cast<HWND>(lParam) == g_aimFovSlider) {
        const int value = std::clamp(static_cast<int>(SendMessageW(g_aimFovSlider, TBM_GETPOS, 0, 0)), 0, 180);
        g_aimFov.store(static_cast<float>(value));
        g_config.aimFov = static_cast<float>(value);
        if (g_aimFovValue) {
            const std::wstring text = std::to_wstring(value) + L"°";
            SetWindowTextW(g_aimFovValue, text.c_str());
        }
        PublishInternalSettings();
        const int code = LOWORD(wParam);
        if (code == TB_ENDTRACK || code == TB_THUMBPOSITION || g_internalMode)
            SaveConfigValue("aim_fov", std::to_string(value));
        return 0;
    }

    if (message == WM_HOTKEY && wParam == HOTKEY_ID) {
        ToggleOverlay();
        return 0;
    }

    if (message == WM_TIMER && wParam == ID_TIMER) {
        UpdateOverlay();
        return 0;
    }

    if (message == WM_CLOSE) {
        DestroyWindow(window);
        return 0;
    }

    if (message == WM_DESTROY) {
        KillTimer(window, ID_TIMER);
        UnregisterHotKey(window, HOTKEY_ID);
        if (g_internalLoaded && g_process.processId &&
            !g_injecting.load(std::memory_order_acquire)) UnloadInternalModule();
        StopWorker();
        StopRenderThread();
        CloseProcess(g_process);
        CloseInternalSettings();
        if (g_overlayWindow) DestroyWindow(g_overlayWindow);
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(window, message, wParam, lParam);
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand) {
    g_instance = instance;
    synergylog::Write(nullptr, L"SynergyOverlay.log",
        "SynergyOverlay 0.3.6 starting injector_bits=%u",
        static_cast<unsigned int>(sizeof(void*) * 8));
    timeBeginPeriod(1);
    g_configPath = (std::filesystem::path(ExecutableDirectory()) / L"config.json").wstring();
    g_offsetsReady = LoadConfig(g_configPath, g_config) && OffsetsConfigured(g_config);
    g_internalDllPath = (std::filesystem::path(ExecutableDirectory()) / L"SynergyInternal.dll").wstring();
    g_maxDistance.store(std::clamp(g_config.maxDistance, 0.0f, 20000.0f));
    g_showFriendlyNpc.store(g_config.showFriendlyNpc);
    g_boxStyleSelection.store(std::clamp(g_config.boxStyle, 0, 1));
    g_autoBhop.store(g_config.autoBhop);
    g_aimbotEnabled.store(g_config.aimbotEnabled);
    g_showFovCircle.store(g_config.showFovCircle);
    g_aimFov.store(std::clamp(g_config.aimFov, 0.0f, 180.0f));
    g_aimTarget.store(std::clamp(g_config.aimTarget, 0, 1));
    g_aimOnFire.store(g_config.aimOnFire);
    g_hotkey = g_config.hotkey == VK_INSERT ? VK_INSERT : VK_F8;
    g_internalMode = g_config.renderMode == 1;
    g_internalVisible = g_config.internalVisible;
    InitializeInternalSettings();
    INITCOMMONCONTROLSEX controls{};
    controls.dwSize = sizeof(controls);
    controls.dwICC = ICC_BAR_CLASSES;
    InitCommonControlsEx(&controls);

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = MainProcedure;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    windowClass.lpszClassName = L"SynergyOverlayMainWindow";
    if (!RegisterClassExW(&windowClass)) return 1;

    g_mainWindow = CreateWindowExW(0, windowClass.lpszClassName, L"SynergyOverlay",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 880, 830, nullptr, nullptr, instance, nullptr);
    if (!g_mainWindow) return 1;

    SetOverlayStatus();
    UpdateInternalUi(false);
    synergylog::Write(nullptr, L"SynergyOverlay.log",
        "Menu initialized config_loaded=%u internal_dll=%ls",
        g_offsetsReady ? 1u : 0u, g_internalDllPath.c_str());

    if (!g_offsetsReady) {
        SetWindowTextW(g_offsetStatus, L"config.json is missing or invalid");
    }

    ShowWindow(g_mainWindow, showCommand);
    UpdateWindow(g_mainWindow);

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    timeEndPeriod(1);
    synergylog::Write(nullptr, L"SynergyOverlay.log",
        "SynergyOverlay exiting code=%ld", static_cast<long>(message.wParam));
    return static_cast<int>(message.wParam);
}
