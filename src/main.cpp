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
#include <utility>

namespace {
constexpr int ID_FIND = 1001;
constexpr int ID_START = 1002;
constexpr int ID_STOP = 1003;
constexpr int ID_EXIT = 1004;
constexpr int ID_HOTKEY = 1005;
constexpr int ID_TIMER = 1006;
constexpr int ID_MODE = 1007;
constexpr int ID_FRIENDLY = 1008;
constexpr int ID_BOX_STYLE = 1009;
constexpr int HOTKEY_ID = 2001;

HWND g_mainWindow = nullptr;
HWND g_gameStatus = nullptr;
HWND g_offsetStatus = nullptr;
HWND g_overlayStatus = nullptr;
HWND g_scanStatus = nullptr;
HWND g_hotkeyCombo = nullptr;
HWND g_modeCombo = nullptr;
HWND g_friendlyCheck = nullptr;
HWND g_boxStyleCombo = nullptr;
HWND g_overlayWindow = nullptr;
HINSTANCE g_instance = nullptr;
Config g_config;
ProcessState g_process;
bool g_offsetsReady = false;
bool g_overlayRunning = false;
bool g_overlayVisible = true;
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
    const wchar_t* state = !g_overlayRunning ? L"Overlay: stopped" : (g_overlayVisible ? L"Overlay: visible" : L"Overlay: hidden");
    const wchar_t* key = g_hotkey == VK_INSERT ? L"Insert" : L"F8";
    const wchar_t* box = g_boxStyleSelection.load() == 0 ? L"2D" : L"3D";
    const wchar_t* friendly = g_showFriendlyNpc.load() ? L"friendly ON" : L"friendly OFF";
    std::wstring text = std::wstring(state) + L" | External | " + box + L" | " + friendly + L" | Hotkey: " + key;
    SetWindowTextW(g_overlayStatus, text.c_str());
}

void SetScanStatus(const ScanStats& stats) {
    wchar_t text[256]{};
    if (!stats.indexRead) {
        wcscpy_s(text, L"NPC scan: failed to read entity index");
    } else if (!stats.entityListRead) {
        swprintf_s(text, L"NPC scan: entity list unreadable | index %d", stats.highestIndex);
    } else if (!stats.matrixValid) {
        swprintf_s(text, L"NPC scan: matrix unavailable | slots %d | pointers %d", stats.slotsRead, stats.nonNullPointers);
    } else {
        swprintf_s(text, L"NPC scan: slots %d | pointers %d | vtables %d | hostile %d | friendly %d | valid %d | boxes %d",
            stats.slotsRead, stats.nonNullPointers, stats.moduleVtables, stats.hostileMatches,
            stats.friendlyMatches, stats.validEntities, stats.projectedEntities);
    }

    const std::wstring value(text);
    if (value != g_lastScanStatus) {
        g_lastScanStatus = value;
        SetWindowTextW(g_scanStatus, value.c_str());
    }
}

void OverlayWorker() {
    using clock = std::chrono::steady_clock;
    auto nextEntityRead = clock::now();
    auto nextFrame = clock::now();
    std::vector<WorldNpc> entities;

    while (!g_workerStop.load()) {
        const auto loopStart = clock::now();

        if (loopStart >= nextEntityRead) {
            ScanStats stats;
            entities = ReadNpcEntities(g_process, g_config, g_showFriendlyNpc.load(), stats);
            {
                std::lock_guard<std::mutex> lock(g_markersMutex);
                g_latestScanStats = stats;
            }
            nextEntityRead = loopStart + std::chrono::milliseconds(250);
        }

        const int width = g_overlayWidth.load();
        const int height = g_overlayHeight.load();

        if (width > 0 && height > 0) {
            float matrix[16]{};
            if (ReadWorldToScreenMatrix(g_process, g_config, matrix)) {
                auto markers = ProjectNpcMarkers(entities, matrix, width, height);
                const auto projected = static_cast<std::int32_t>(markers.size());
                {
                    std::lock_guard<std::mutex> lock(g_markersMutex);
                    g_latestMarkers = std::move(markers);
                    g_latestScanStats.matrixValid = true;
                    g_latestScanStats.projectedEntities = projected;
                }
            } else {
                std::lock_guard<std::mutex> lock(g_markersMutex);
                g_latestMarkers.clear();
                g_latestScanStats.matrixValid = false;
                g_latestScanStats.projectedEntities = 0;
            }
        } else {
            std::lock_guard<std::mutex> lock(g_markersMutex);
            g_latestMarkers.clear();
            g_latestScanStats.matrixValid = false;
            g_latestScanStats.projectedEntities = 0;
        }

        nextFrame += std::chrono::milliseconds(16);
        const auto now = clock::now();
        if (nextFrame <= now) nextFrame = now + std::chrono::milliseconds(2);
        std::this_thread::sleep_until(nextFrame);
    }
}

void StopWorker() {
    g_workerStop.store(true);
    if (g_worker.joinable()) g_worker.join();
    {
        std::lock_guard<std::mutex> lock(g_markersMutex);
        g_latestMarkers.clear();
        g_latestScanStats = {};
    }
    g_lastScanStatus.clear();
}

void StopOverlay();

void FindGame() {
    if (g_overlayRunning) StopOverlay();

    if (!AttachProcess(g_process, g_config)) {
        SetWindowTextW(g_gameStatus, L"Synergy client/engine modules not found or access denied");
        SetWindowTextW(g_offsetStatus, L"Check that the game is running and uses the supplied DLL build");
        return;
    }

    wchar_t text[160]{};
    swprintf_s(text, L"Synergy x86 client found | PID %lu", g_process.processId);
    SetWindowTextW(g_gameStatus, text);

    if (!g_process.layoutValidated) {
        SetWindowTextW(g_offsetStatus, L"DLL layout mismatch: unsupported game build");
    } else if (!g_offsetsReady) {
        SetWindowTextW(g_offsetStatus, L"Offsets not configured");
    } else {
        SetWindowTextW(g_offsetStatus, L"DLL layout verified | NPC scan enabled");
    }
}

void StopOverlay() {
    g_overlayRunning = false;
    g_overlayVisible = false;
    StopWorker();
    if (g_overlayWindow) ShowWindow(g_overlayWindow, SW_HIDE);
    CloseProcess(g_process);
    SetOverlayStatus();
    SetWindowTextW(g_gameStatus, L"Game: not attached");
    g_lastScanStatus.clear();
    SetWindowTextW(g_scanStatus, L"NPC scan: idle");
}

void StartOverlay() {
    if (!g_process.handle) FindGame();
    if (!g_process.handle) return;

    if (!g_offsetsReady) {
        SetWindowTextW(g_offsetStatus, L"Offsets not configured");
        return;
    }

    if (!g_process.layoutValidated) {
        SetWindowTextW(g_offsetStatus, L"DLL layout mismatch: unsupported game build");
        return;
    }

    if (!g_process.gameWindow || !IsWindow(g_process.gameWindow)) {
        SetWindowTextW(g_gameStatus, L"Game process found, but its window is unavailable");
        return;
    }

    if (!g_overlayWindow && !CreateOverlayWindow(g_instance, g_overlayWindow)) {
        SetWindowTextW(g_overlayStatus, L"Overlay window creation failed");
        return;
    }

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

void SelectOverlayMode() {
    const int selection = static_cast<int>(SendMessageW(g_modeCombo, CB_GETCURSEL, 0, 0));
    if (selection == 1) {
        SendMessageW(g_modeCombo, CB_SETCURSEL, 0, 0);
        MessageBoxW(g_mainWindow,
            L"Synergy's client-plugin loader requires a Valve-signed module. An unsigned internal build would require disabling the module-signature protection or injecting code into the game. This build does neither; External remains available.",
            L"Internal mode unavailable", MB_OK | MB_ICONINFORMATION);
    }
}

void UpdateOverlay() {
    if (!g_overlayRunning || !g_process.handle) return;

    if (WaitForSingleObject(g_process.handle, 0) == WAIT_OBJECT_0) {
        StopOverlay();
        return;
    }

    if (!g_process.gameWindow || !IsWindow(g_process.gameWindow)) {
        g_process.gameWindow = nullptr;
        EnumWindows([](HWND window, LPARAM parameter) -> BOOL {
            auto* process = reinterpret_cast<ProcessState*>(parameter);
            DWORD owner = 0;
            GetWindowThreadProcessId(window, &owner);
            if (owner == process->processId && IsWindowVisible(window) && GetWindow(window, GW_OWNER) == nullptr) {
                process->gameWindow = window;
                return FALSE;
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&g_process));
    }

    if (!g_process.gameWindow || IsIconic(g_process.gameWindow)) {
        g_overlayWidth.store(0);
        g_overlayHeight.store(0);
        RECT hiddenBounds{};
        UpdateOverlayWindow(g_overlayWindow, hiddenBounds, {}, false, SelectedBoxStyle());
        ScanStats stats;
        {
            std::lock_guard<std::mutex> lock(g_markersMutex);
            stats = g_latestScanStats;
        }
        SetScanStatus(stats);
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

    UpdateOverlayWindow(g_overlayWindow, screenBounds, markers, g_overlayVisible, SelectedBoxStyle());
    SetScanStatus(stats);
}

void CreateControls(HWND window) {
    CreateWindowExW(0, L"STATIC", L"Synergy NPC Overlay", WS_CHILD | WS_VISIBLE, 22, 18, 460, 30, window, nullptr, g_instance, nullptr);
    g_gameStatus = CreateWindowExW(0, L"STATIC", L"Game: not found", WS_CHILD | WS_VISIBLE, 24, 56, 540, 24, window, nullptr, g_instance, nullptr);
    g_offsetStatus = CreateWindowExW(0, L"STATIC", L"Offsets not configured", WS_CHILD | WS_VISIBLE, 24, 82, 540, 24, window, nullptr, g_instance, nullptr);
    g_overlayStatus = CreateWindowExW(0, L"STATIC", L"Overlay: stopped | External | 3D | friendly OFF | Hotkey: F8", WS_CHILD | WS_VISIBLE, 24, 108, 550, 24, window, nullptr, g_instance, nullptr);
    g_scanStatus = CreateWindowExW(0, L"STATIC", L"NPC scan: idle", WS_CHILD | WS_VISIBLE, 24, 136, 550, 38, window, nullptr, g_instance, nullptr);

    CreateWindowExW(0, L"BUTTON", L"Find Synergy game", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 24, 183, 150, 34, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_FIND)), g_instance, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Start overlay", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 187, 183, 130, 34, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_START)), g_instance, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Stop overlay", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 330, 183, 130, 34, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_STOP)), g_instance, nullptr);

    CreateWindowExW(0, L"STATIC", L"Toggle hotkey:", WS_CHILD | WS_VISIBLE, 24, 244, 110, 24, window, nullptr, g_instance, nullptr);
    g_hotkeyCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL, 140, 239, 120, 150, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_HOTKEY)), g_instance, nullptr);
    SendMessageW(g_hotkeyCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"F8"));
    SendMessageW(g_hotkeyCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Insert"));
    SendMessageW(g_hotkeyCombo, CB_SETCURSEL, 0, 0);

    CreateWindowExW(0, L"STATIC", L"Overlay mode:", WS_CHILD | WS_VISIBLE, 24, 287, 110, 24, window, nullptr, g_instance, nullptr);
    g_modeCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL, 140, 282, 270, 150, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_MODE)), g_instance, nullptr);
    SendMessageW(g_modeCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"External (read-only)"));
    SendMessageW(g_modeCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Internal (Valve signature required)"));
    SendMessageW(g_modeCombo, CB_SETCURSEL, 0, 0);

    g_friendlyCheck = CreateWindowExW(0, L"BUTTON", L"Show friendly / neutral NPCs", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 24, 330, 270, 26, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_FRIENDLY)), g_instance, nullptr);
    SendMessageW(g_friendlyCheck, BM_SETCHECK, BST_UNCHECKED, 0);

    CreateWindowExW(0, L"STATIC", L"Box style:", WS_CHILD | WS_VISIBLE, 24, 371, 110, 24, window, nullptr, g_instance, nullptr);
    g_boxStyleCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL, 140, 366, 160, 120, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_BOX_STYLE)), g_instance, nullptr);
    SendMessageW(g_boxStyleCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"2D box"));
    SendMessageW(g_boxStyleCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"3D box"));
    SendMessageW(g_boxStyleCombo, CB_SETCURSEL, 1, 0);

    CreateWindowExW(0, L"STATIC", L"F8 / Insert toggles the overlay. Green: hostile. Blue: friendly.", WS_CHILD | WS_VISIBLE, 24, 416, 445, 24, window, nullptr, g_instance, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Exit", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 475, 410, 85, 32, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_EXIT)), g_instance, nullptr);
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
        if (identifier == ID_FIND && HIWORD(wParam) == BN_CLICKED) FindGame();
        if (identifier == ID_START && HIWORD(wParam) == BN_CLICKED) StartOverlay();
        if (identifier == ID_STOP && HIWORD(wParam) == BN_CLICKED) StopOverlay();
        if (identifier == ID_EXIT && HIWORD(wParam) == BN_CLICKED) DestroyWindow(window);
        if (identifier == ID_HOTKEY && HIWORD(wParam) == CBN_SELCHANGE) RegisterSelectedHotkey();
        if (identifier == ID_MODE && HIWORD(wParam) == CBN_SELCHANGE) SelectOverlayMode();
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
        StopOverlay();
        if (g_overlayWindow) DestroyWindow(g_overlayWindow);
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(window, message, wParam, lParam);
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand) {
    g_instance = instance;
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

    g_mainWindow = CreateWindowExW(0, windowClass.lpszClassName, L"SynergyOverlay", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 600, 500, nullptr, nullptr, instance, nullptr);
    if (!g_mainWindow) return 1;

    SetWindowTextW(g_offsetStatus, g_offsetsReady ? L"Offsets loaded from config.json" : L"Offsets not configured");
    ShowWindow(g_mainWindow, showCommand);
    UpdateWindow(g_mainWindow);

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    return static_cast<int>(message.wParam);
}
