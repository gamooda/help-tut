#include "config.hpp"
#include "process.hpp"
#include "overlay.hpp"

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
#include <shellscalingapi.h>
#include <utility>

namespace {
constexpr int ID_EXIT = 1004;
constexpr int ID_HOTKEY = 1005;
constexpr int ID_TIMER = 1006;
constexpr int ID_FRIENDLY = 1008;
constexpr int ID_BOX_STYLE = 1009;
constexpr int HOTKEY_ID = 2001;

HWND g_mainWindow = nullptr;
HWND g_gameStatus = nullptr;
HWND g_offsetStatus = nullptr;
HWND g_overlayStatus = nullptr;
HWND g_scanStatus = nullptr;
HWND g_hotkeyCombo = nullptr;
HWND g_friendlyCheck = nullptr;
HWND g_boxStyleCombo = nullptr;
HWND g_overlayWindow = nullptr;
HINSTANCE g_instance = nullptr;
Config g_config;
ProcessState g_process;
bool g_offsetsReady = false;
bool g_overlayRunning = false;
bool g_overlayVisible = true;
bool g_gameWasForeground = false;
UINT g_hotkey = VK_F8;
std::atomic_bool g_workerStop{true};
std::atomic_bool g_showFriendlyNpc{false};
std::atomic_int g_boxStyleSelection{1};
std::atomic_int g_overlayWidth{0};
std::atomic_int g_overlayHeight{0};
std::thread g_worker;
std::mutex g_markersMutex;
std::vector<EntityMarker> g_latestMarkers;
ScanStats g_latestScanStats;
std::wstring g_lastScanStatus;
std::chrono::steady_clock::time_point g_nextAttachTry{};
std::chrono::steady_clock::time_point g_nextWindowRefresh{};

std::wstring ExecutableDirectory() {
    std::wstring path(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    path.resize(length);
    return std::filesystem::path(path).parent_path().wstring();
}

BoxStyle SelectedBoxStyle() {
    return g_boxStyleSelection.load() == 0 ? BoxStyle::TwoD : BoxStyle::ThreeD;
}

void SetOverlayStatus() {
    const wchar_t* state = !g_overlayRunning ? L"Waiting for Synergy" :
        (g_overlayVisible ? L"Automatic overlay enabled" : L"Overlay hidden");
    const wchar_t* box = g_boxStyleSelection.load() == 0 ? L"2D" : L"3D";
    const wchar_t* friendly = g_showFriendlyNpc.load() ? L"friendly ON" : L"friendly OFF";
    const wchar_t* key = g_hotkey == VK_INSERT ? L"Insert" : L"F8";
    const std::wstring text = std::wstring(state) + L" | " + box + L" | " + friendly + L" | " + key;
    SetWindowTextW(g_overlayStatus, text.c_str());
}

void SetScanStatus(const ScanStats& stats) {
    wchar_t text[256]{};
    if (!stats.matrixValid) {
        wcscpy_s(text, L"Waiting for an active in-game camera");
    } else if (!stats.indexRead) {
        wcscpy_s(text, L"NPC scan: entity index unavailable");
    } else if (!stats.entityListRead) {
        swprintf_s(text, L"NPC scan: entity list unreadable | index %d", stats.highestIndex);
    } else {
        swprintf_s(text, L"Slots %d | pointers %d | vtables %d | classes %d | teams %d | life %d | bbox %d\nHostile %d | friendly %d | valid %d | boxes %d | ClientClass %d | HP %d | ARM %d",
            stats.slotsRead, stats.nonNullPointers, stats.moduleVtables, stats.classMatches,
            stats.teamMatches, stats.lifeStatePassed, stats.bboxPassed, stats.hostileMatches,
            stats.friendlyMatches, stats.validEntities, stats.projectedEntities,
            stats.clientClasses, stats.netvarHealth, stats.netvarArmor);
    }

    const std::wstring value(text);
    if (value != g_lastScanStatus) {
        g_lastScanStatus = value;
        SetWindowTextW(g_scanStatus, value.c_str());
    }
}

void OverlayWorker() {
    using clock = std::chrono::steady_clock;
    auto nextEntityScan = clock::now();
    auto nextFrame = clock::now();
    auto lastGoodMatrixTime = clock::time_point{};
    bool hasGoodMatrix = false;
    float lastGoodMatrix[16]{};
    std::vector<CachedNpc> cachedEntities;
    ScanStats scanStats{};

    while (!g_workerStop.load()) {
        const auto now = clock::now();
        float matrix[16]{};
        bool matrixValid = ReadWorldToScreenMatrix(g_process, g_config, matrix);

        if (matrixValid) {
            std::copy(std::begin(matrix), std::end(matrix), std::begin(lastGoodMatrix));
            lastGoodMatrixTime = now;
            hasGoodMatrix = true;
        } else if (hasGoodMatrix && now - lastGoodMatrixTime <= std::chrono::milliseconds(45)) {
            std::copy(std::begin(lastGoodMatrix), std::end(lastGoodMatrix), std::begin(matrix));
            matrixValid = true;
        }

        if (now >= nextEntityScan) {
            cachedEntities = ScanNpcEntities(g_process, g_config, g_showFriendlyNpc.load(), scanStats);
            nextEntityScan = now + std::chrono::milliseconds(500);
        }

        if (matrixValid) {
            const int width = g_overlayWidth.load();
            const int height = g_overlayHeight.load();

            if (width > 0 && height > 0) {
                const auto snapshots = ReadCachedNpcSnapshots(g_process, g_config, cachedEntities, scanStats);
                auto markers = ProjectNpcMarkers(snapshots, matrix, width, height);
                scanStats.matrixValid = true;
                scanStats.projectedEntities = static_cast<std::int32_t>(markers.size());

                std::lock_guard<std::mutex> lock(g_markersMutex);
                g_latestMarkers = std::move(markers);
                g_latestScanStats = scanStats;
            } else {
                std::lock_guard<std::mutex> lock(g_markersMutex);
                g_latestMarkers.clear();
                scanStats.matrixValid = true;
                scanStats.projectedEntities = 0;
                scanStats.validEntities = 0;
                g_latestScanStats = scanStats;
            }
        } else if (!hasGoodMatrix || now - lastGoodMatrixTime > std::chrono::milliseconds(120)) {
            std::lock_guard<std::mutex> lock(g_markersMutex);
            g_latestMarkers.clear();
            scanStats.matrixValid = false;
            scanStats.projectedEntities = 0;
            scanStats.validEntities = 0;
            g_latestScanStats = scanStats;
        }

        nextFrame += std::chrono::milliseconds(8);
        const auto afterWork = clock::now();
        if (nextFrame <= afterWork) nextFrame = afterWork + std::chrono::milliseconds(2);
        std::this_thread::sleep_until(nextFrame);
    }
}

void OverlayWorker() {
    using clock = std::chrono::steady_clock;
    auto nextEntityRead = clock::now();
    auto nextFrame = clock::now();
    auto lastGoodMatrixTime = clock::time_point{};
    bool hasGoodMatrix = false;
    float lastGoodMatrix[16]{};
    std::vector<WorldNpc> entities;
    std::vector<EntityMarker> previousMarkers;
    ScanStats scanStats{};

    while (!g_workerStop.load()) {
        const auto now = clock::now();
        float matrix[16]{};
        bool matrixValid = ReadWorldToScreenMatrix(g_process, g_config, matrix);

        if (matrixValid) {
            std::copy(std::begin(matrix), std::end(matrix), std::begin(lastGoodMatrix));
            lastGoodMatrixTime = now;
            hasGoodMatrix = true;
        } else if (hasGoodMatrix && now - lastGoodMatrixTime <= std::chrono::milliseconds(45)) {
            std::copy(std::begin(lastGoodMatrix), std::end(lastGoodMatrix), std::begin(matrix));
            matrixValid = true;
        }

        if (matrixValid) {
            if (now >= nextEntityRead) {
                entities = ReadNpcEntities(g_process, g_config, g_showFriendlyNpc.load(), scanStats);
                nextEntityRead = now + std::chrono::milliseconds(250);
            }

            const int width = g_overlayWidth.load();
            const int height = g_overlayHeight.load();

            if (width > 0 && height > 0) {
                auto markers = ProjectNpcMarkers(entities, matrix, width, height);
                markers = StabilizeMarkers(previousMarkers, markers, width, height);
                previousMarkers = markers;
                scanStats.matrixValid = true;
                scanStats.projectedEntities = static_cast<std::int32_t>(markers.size());

                std::lock_guard<std::mutex> lock(g_markersMutex);
                g_latestMarkers = std::move(markers);
                g_latestScanStats = scanStats;
            } else {
                std::lock_guard<std::mutex> lock(g_markersMutex);
                g_latestMarkers.clear();
                scanStats.matrixValid = true;
                scanStats.projectedEntities = 0;
                g_latestScanStats = scanStats;
                previousMarkers.clear();
            }
        } else if (!hasGoodMatrix || now - lastGoodMatrixTime > std::chrono::milliseconds(120)) {
            std::lock_guard<std::mutex> lock(g_markersMutex);
            g_latestMarkers.clear();
            scanStats.matrixValid = false;
            scanStats.projectedEntities = 0;
            g_latestScanStats = scanStats;
            previousMarkers.clear();
        }

        nextFrame += std::chrono::milliseconds(8);
        const auto afterWork = clock::now();
        if (nextFrame <= afterWork) nextFrame = afterWork + std::chrono::milliseconds(2);
        std::this_thread::sleep_until(nextFrame);
    }
}

void StartWorker() {
    if (g_overlayRunning || !g_process.handle) return;

    {
        std::lock_guard<std::mutex> lock(g_markersMutex);
        g_latestMarkers.clear();
        g_latestScanStats = {};
    }

    g_overlayRunning = true;
    g_overlayVisible = true;
    g_workerStop.store(false);
    g_worker = std::thread(OverlayWorker);
    SetOverlayStatus();
}

void StopWorker() {
    g_workerStop.store(true);
    if (g_worker.joinable()) g_worker.join();
    g_overlayRunning = false;

    {
        std::lock_guard<std::mutex> lock(g_markersMutex);
        g_latestMarkers.clear();
        g_latestScanStats = {};
    }

    g_lastScanStatus.clear();
    if (g_overlayWindow) ShowWindow(g_overlayWindow, SW_HIDE);
    SetOverlayStatus();
    SetWindowTextW(g_scanStatus, L"NPC scan: idle");
}

void DetachGame(const wchar_t* reason) {
    StopWorker();
    CloseProcess(g_process);
    g_gameWasForeground = false;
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
        return;
    }

    if (!g_process.layoutValidated) {
        CloseProcess(g_process);
        SetWindowTextW(g_gameStatus, L"Synergy found, but this DLL build is unsupported");
        return;
    }

    wchar_t text[160]{};
    swprintf_s(text, L"Synergy attached | PID %lu", g_process.processId);
    SetWindowTextW(g_gameStatus, text);
    SetWindowTextW(g_offsetStatus, L"Client/engine layout verified | waiting for an active game view");
    StartWorker();
}

void ToggleOverlay() {
    if (!g_overlayRunning) return;
    g_overlayVisible = !g_overlayVisible;
    if (!g_overlayVisible && g_overlayWindow) ShowWindow(g_overlayWindow, SW_HIDE);
    SetOverlayStatus();
}

void RegisterSelectedHotkey() {
    UnregisterHotKey(g_mainWindow, HOTKEY_ID);
    const int selection = static_cast<int>(SendMessageW(g_hotkeyCombo, CB_GETCURSEL, 0, 0));
    g_hotkey = selection == 1 ? VK_INSERT : VK_F8;

    if (!RegisterHotKey(g_mainWindow, HOTKEY_ID, MOD_NOREPEAT, g_hotkey)) {
        SetWindowTextW(g_overlayStatus, L"Hotkey registration failed");
        return;
    }

    SetOverlayStatus();
}

bool IsGameForeground() {
    return g_process.gameWindow &&
        IsWindow(g_process.gameWindow) &&
        !IsIconic(g_process.gameWindow);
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

    const bool gameForeground = IsGameForeground();
    if (!gameForeground) {
        g_overlayWidth.store(0);
        g_overlayHeight.store(0);
        if (g_overlayWindow && IsWindowVisible(g_overlayWindow)) ShowWindow(g_overlayWindow, SW_HIDE);

        if (g_gameWasForeground) {
            SetWindowTextW(g_offsetStatus, L"Overlay paused while the game window is minimized or unavailable");
            g_gameWasForeground = false;
        }

        ScanStats stats;
        {
            std::lock_guard<std::mutex> lock(g_markersMutex);
            stats = g_latestScanStats;
        }
        SetScanStatus(stats);
        return;
    }

    if (!g_gameWasForeground) {
        SetWindowTextW(g_offsetStatus, L"Game window active | overlay will appear when NPCs are available");
        g_gameWasForeground = true;
    }

    if (!g_process.gameWindow || IsIconic(g_process.gameWindow)) {
        g_overlayWidth.store(0);
        g_overlayHeight.store(0);
        if (g_overlayWindow) ShowWindow(g_overlayWindow, SW_HIDE);
        return;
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

    std::vector<EntityMarker> markers;
    ScanStats stats;
    {
        std::lock_guard<std::mutex> lock(g_markersMutex);
        markers = g_latestMarkers;
        stats = g_latestScanStats;
    }

    const bool show = g_overlayVisible && stats.matrixValid && !markers.empty();
    if (show && !g_overlayWindow) {
        if (!CreateOverlayWindow(g_instance, g_overlayWindow)) {
            SetWindowTextW(g_offsetStatus, L"Unable to create the transparent game overlay");
            return;
        }
    }

    if (g_overlayWindow) {
        UpdateOverlayWindow(g_overlayWindow, screenBounds, markers, show, SelectedBoxStyle());
    }

    if (stats.matrixValid && markers.empty()) {
        SetWindowTextW(g_offsetStatus, L"Game view active | waiting for supported live NPCs");
    } else if (stats.matrixValid && !markers.empty()) {
        SetWindowTextW(g_offsetStatus, L"NPC overlay active inside the Synergy window");
    }

    SetScanStatus(stats);
}

void CreateControls(HWND window) {
    CreateWindowExW(0, L"STATIC", L"Synergy NPC Overlay", WS_CHILD | WS_VISIBLE, 22, 18, 460, 30, window, nullptr, g_instance, nullptr);
    g_gameStatus = CreateWindowExW(0, L"STATIC", L"Searching for Synergy...", WS_CHILD | WS_VISIBLE, 24, 58, 520, 24, window, nullptr, g_instance, nullptr);
    g_offsetStatus = CreateWindowExW(0, L"STATIC", L"Waiting for Synergy process and game DLLs", WS_CHILD | WS_VISIBLE, 24, 84, 520, 24, window, nullptr, g_instance, nullptr);
    g_overlayStatus = CreateWindowExW(0, L"STATIC", L"Waiting for Synergy | 3D | friendly OFF | F8", WS_CHILD | WS_VISIBLE, 24, 110, 520, 24, window, nullptr, g_instance, nullptr);
    g_scanStatus = CreateWindowExW(0, L"STATIC", L"NPC scan: waiting for a game view", WS_CHILD | WS_VISIBLE, 24, 138, 530, 38, window, nullptr, g_instance, nullptr);

    CreateWindowExW(0, L"STATIC", L"Toggle hotkey:", WS_CHILD | WS_VISIBLE, 24, 196, 110, 24, window, nullptr, g_instance, nullptr);
    g_hotkeyCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
        140, 191, 120, 130, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_HOTKEY)), g_instance, nullptr);
    SendMessageW(g_hotkeyCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"F8"));
    SendMessageW(g_hotkeyCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Insert"));
    SendMessageW(g_hotkeyCombo, CB_SETCURSEL, 0, 0);

    g_friendlyCheck = CreateWindowExW(0, L"BUTTON", L"Show friendly / neutral NPCs", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
        24, 238, 290, 26, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_FRIENDLY)), g_instance, nullptr);
    SendMessageW(g_friendlyCheck, BM_SETCHECK, BST_UNCHECKED, 0);

    CreateWindowExW(0, L"STATIC", L"Box style:", WS_CHILD | WS_VISIBLE, 24, 280, 110, 24, window, nullptr, g_instance, nullptr);
    g_boxStyleCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
        140, 275, 160, 120, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_BOX_STYLE)), g_instance, nullptr);
    SendMessageW(g_boxStyleCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"2D box"));
    SendMessageW(g_boxStyleCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"3D box"));
    SendMessageW(g_boxStyleCombo, CB_SETCURSEL, 1, 0);

    CreateWindowExW(0, L"STATIC", L"Green: enemies. Blue: friendly. F8 / Insert: show or hide.", WS_CHILD | WS_VISIBLE,
        24, 320, 440, 24, window, nullptr, g_instance, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Exit", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        445, 314, 85, 32, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_EXIT)), g_instance, nullptr);
}

LRESULT CALLBACK MainProcedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_CREATE) {
        CreateControls(window);
        RegisterHotKey(window, HOTKEY_ID, MOD_NOREPEAT, VK_F8);
        SetTimer(window, ID_TIMER, 16, nullptr);
        return 0;
    }

    if (message == WM_COMMAND) {
        const int identifier = LOWORD(wParam);
        if (identifier == ID_EXIT && HIWORD(wParam) == BN_CLICKED) DestroyWindow(window);
        if (identifier == ID_HOTKEY && HIWORD(wParam) == CBN_SELCHANGE) RegisterSelectedHotkey();
        if (identifier == ID_FRIENDLY && HIWORD(wParam) == BN_CLICKED) {
            g_showFriendlyNpc.store(SendMessageW(g_friendlyCheck, BM_GETCHECK, 0, 0) == BST_CHECKED);
            SetOverlayStatus();
        }
        if (identifier == ID_BOX_STYLE && HIWORD(wParam) == CBN_SELCHANGE) {
            g_boxStyleSelection.store(static_cast<int>(SendMessageW(g_boxStyleCombo, CB_GETCURSEL, 0, 0)));
            SetOverlayStatus();
        }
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
        StopWorker();
        CloseProcess(g_process);
        if (g_overlayWindow) DestroyWindow(g_overlayWindow);
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(window, message, wParam, lParam);
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand) {
    g_instance = instance;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const auto configPath = (std::filesystem::path(ExecutableDirectory()) / L"config.json").wstring();
    g_offsetsReady = LoadConfig(configPath, g_config) && OffsetsConfigured(g_config);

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
        CW_USEDEFAULT, CW_USEDEFAULT, 580, 405, nullptr, nullptr, instance, nullptr);
    if (!g_mainWindow) return 1;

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

    return static_cast<int>(message.wParam);
}
