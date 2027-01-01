#include "overlay.hpp"

#include <string>

namespace {
std::vector<EntityMarker> g_markers;

LRESULT CALLBACK OverlayProcedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_PAINT) {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        RECT client{};
        GetClientRect(window, &client);
        HBRUSH background = CreateSolidBrush(RGB(0, 0, 0));
        FillRect(dc, &client, background);
        DeleteObject(background);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(240, 245, 255));
        HPEN pen = CreatePen(PS_SOLID, 2, RGB(90, 220, 150));
        HGDIOBJ oldPen = SelectObject(dc, pen);
        HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(HOLLOW_BRUSH));
        for (const auto& marker : g_markers) {
            Rectangle(dc, marker.bounds.left, marker.bounds.top, marker.bounds.right, marker.bounds.bottom);
            RECT label = marker.bounds;
            label.top -= 20;
            label.bottom = label.top + 18;
            DrawTextW(dc, marker.label.c_str(), static_cast<int>(marker.label.size()), &label, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        }
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(pen);
        EndPaint(window, &paint);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}
}

bool CreateOverlayWindow(HINSTANCE instance, HWND& window) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW windowClass{};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.lpfnWndProc = OverlayProcedure;
        windowClass.hInstance = instance;
        windowClass.lpszClassName = L"SynergyOverlayWindow";
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        registered = true;
    }

    window = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"SynergyOverlayWindow",
        L"SynergyOverlay",
        WS_POPUP,
        0, 0, 1, 1,
        nullptr,
        nullptr,
        instance,
        nullptr
    );
    if (!window) return false;
    SetLayeredWindowAttributes(window, RGB(0, 0, 0), 255, LWA_COLORKEY);
    return true;
}

void UpdateOverlayWindow(HWND window, const RECT& bounds, const std::vector<EntityMarker>& markers, bool visible) {
    if (!window) return;
    g_markers = markers;
    if (!visible || bounds.right <= bounds.left || bounds.bottom <= bounds.top) {
        ShowWindow(window, SW_HIDE);
        return;
    }
    SetWindowPos(window, HWND_TOPMOST, bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(window, nullptr, TRUE);
}
