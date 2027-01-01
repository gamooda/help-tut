#include "overlay.hpp"

#include <algorithm>
#include <string>

namespace {
std::vector<EntityMarker> g_markers;
RECT g_lastBounds{};
bool g_hasBounds = false;
HPEN g_boxPen = nullptr;
HPEN g_textOutlinePen = nullptr;
HBRUSH g_backgroundBrush = nullptr;
HFONT g_font = nullptr;

bool SameRect(const RECT& a, const RECT& b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

bool SameMarkers(const std::vector<EntityMarker>& left, const std::vector<EntityMarker>& right) {
    if (left.size() != right.size()) return false;
    for (std::size_t index = 0; index < left.size(); ++index) {
        if (!SameRect(left[index].bounds, right[index].bounds)) return false;
        if (left[index].name != right[index].name) return false;
        if (left[index].details != right[index].details) return false;
    }
    return true;
}

void DrawOutlinedText(HDC dc, const std::wstring& text, RECT rect) {
    if (text.empty()) return;
    SetTextColor(dc, RGB(0, 0, 0));
    OffsetRect(&rect, -1, 0);
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &rect, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
    OffsetRect(&rect, 2, 0);
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &rect, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
    OffsetRect(&rect, -1, -1);
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &rect, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
    OffsetRect(&rect, 0, 2);
    SetTextColor(dc, RGB(242, 246, 255));
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &rect, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
}
 
LRESULT CALLBACK OverlayProcedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (message == WM_ERASEBKGND) return 1;

    if (message == WM_PAINT) {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        RECT client{};
        GetClientRect(window, &client);

        if (g_backgroundBrush) FillRect(dc, &client, g_backgroundBrush);

        SetBkMode(dc, TRANSPARENT);
        if (g_font) SelectObject(dc, g_font);

        HGDIOBJ oldPen = g_boxPen ? SelectObject(dc, g_boxPen) : nullptr;
        HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(HOLLOW_BRUSH));

        for (const auto& marker : g_markers) {
            Rectangle(dc, marker.bounds.left, marker.bounds.top, marker.bounds.right, marker.bounds.bottom);

            RECT nameRect = marker.bounds;
            nameRect.left -= 50;
            nameRect.right += 50;
            nameRect.top -= 23;
            nameRect.bottom = nameRect.top + 20;
            DrawOutlinedText(dc, marker.name, nameRect);

            if (!marker.details.empty()) {
                RECT detailsRect = marker.bounds;
                detailsRect.left -= 72;
                detailsRect.right += 72;
                detailsRect.top = marker.bounds.bottom + 1;
                detailsRect.bottom = detailsRect.top + 18;
                DrawOutlinedText(dc, marker.details, detailsRect);
            }
        }

        SelectObject(dc, oldBrush);
        if (oldPen) SelectObject(dc, oldPen);
        EndPaint(window, &paint);
        return 0;
    }

    if (message == WM_DESTROY) {
        if (g_boxPen) DeleteObject(g_boxPen);
        if (g_textOutlinePen) DeleteObject(g_textOutlinePen);
        if (g_backgroundBrush) DeleteObject(g_backgroundBrush);
        if (g_font) DeleteObject(g_font);
        g_boxPen = nullptr;
        g_textOutlinePen = nullptr;
        g_backgroundBrush = nullptr;
        g_font = nullptr;
        g_markers.clear();
        g_hasBounds = false;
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

    g_boxPen = CreatePen(PS_SOLID, 2, RGB(90, 220, 150));
    g_textOutlinePen = CreatePen(PS_SOLID, 1, RGB(0, 0, 0));
    g_backgroundBrush = CreateSolidBrush(RGB(0, 0, 0));
    g_font = CreateFontW(14, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");

    SetLayeredWindowAttributes(window, RGB(0, 0, 0), 255, LWA_COLORKEY);
    return true;
}

void UpdateOverlayWindow(HWND window, const RECT& bounds, const std::vector<EntityMarker>& markers, bool visible) {
    if (!window) return;

    const bool markersChanged = !SameMarkers(g_markers, markers);
    if (markersChanged) g_markers = markers;

    if (!visible || bounds.right <= bounds.left || bounds.bottom <= bounds.top) {
        if (IsWindowVisible(window)) ShowWindow(window, SW_HIDE);
        g_hasBounds = false;
        return;
    }

    if (!g_hasBounds || !SameRect(g_lastBounds, bounds) || !IsWindowVisible(window)) {
        SetWindowPos(window, HWND_TOPMOST, bounds.left, bounds.top,
            bounds.right - bounds.left, bounds.bottom - bounds.top,
            SWP_NOACTIVATE | SWP_SHOWWINDOW);
        g_lastBounds = bounds;
        g_hasBounds = true;
    }

    if (markersChanged) InvalidateRect(window, nullptr, FALSE);
}
