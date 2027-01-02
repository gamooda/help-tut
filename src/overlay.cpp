#include "overlay.hpp"
#include "logging.hpp"

#include <windows.h>
#include <unknwn.h>
#include <dwmapi.h>
#include <gdiplus.h>
#include <algorithm>
#include <cstring>
#include <string>
#include <atomic>
#include <chrono>
#include <cmath>

namespace {
ULONG_PTR g_gdiplusToken = 0;
HDC g_surfaceDc = nullptr;
HBITMAP g_surfaceBitmap = nullptr;
HGDIOBJ g_previousBitmap = nullptr;
void* g_surfaceBits = nullptr;
int g_surfaceWidth = 0;
int g_surfaceHeight = 0;
bool g_windowVisible = false;

void LogOverlayStage(const char* operation, double durationMs) {
    static std::atomic<ULONGLONG> lastDraw{0};
    static std::atomic<ULONGLONG> lastWindow{0};
    static std::atomic<ULONGLONG> lastSurface{0};
    std::atomic<ULONGLONG>* gate = &lastWindow;
    if (std::strcmp(operation, "draw") == 0) gate = &lastDraw;
    else if (std::strcmp(operation, "dib_surface") == 0) gate = &lastSurface;
    const ULONGLONG now = GetTickCount64();
    ULONGLONG previous = gate->load(std::memory_order_relaxed);
    if (now - previous < 250 ||
        !gate->compare_exchange_strong(previous, now, std::memory_order_relaxed)) return;
    synergylog::Write(nullptr, L"SynergyOverlay.log",
        "SPIKE operation=%s duration_ms=%.3f", operation, durationMs);
}

bool EnsureSurface(int width, int height) {
    if (width <= 0 || height <= 0) return false;
    if (g_surfaceBitmap && g_surfaceWidth == width && g_surfaceHeight == height) return true;

    if (g_surfaceDc && g_previousBitmap) SelectObject(g_surfaceDc, g_previousBitmap);
    if (g_surfaceBitmap) DeleteObject(g_surfaceBitmap);
    g_surfaceBitmap = nullptr;
    g_surfaceBits = nullptr;
    g_surfaceWidth = 0;
    g_surfaceHeight = 0;

    const auto surfaceStart = std::chrono::steady_clock::now();
    if (!g_surfaceDc) {
        g_surfaceDc = CreateCompatibleDC(nullptr);
        if (!g_surfaceDc) return false;
    }

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;

    g_surfaceBitmap = CreateDIBSection(g_surfaceDc, &info, DIB_RGB_COLORS, &g_surfaceBits, nullptr, 0);
    if (!g_surfaceBitmap || !g_surfaceBits) return false;

    g_previousBitmap = SelectObject(g_surfaceDc, g_surfaceBitmap);
    g_surfaceWidth = width;
    g_surfaceHeight = height;
    const double surfaceMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - surfaceStart).count();
    synergylog::Write(nullptr, L"SynergyOverlay.log",
        "DIB surface allocated width=%d height=%d bytes=%llu", width, height,
        static_cast<unsigned long long>(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4));
    if (surfaceMs > 2.0) LogOverlayStage("dib_surface", surfaceMs);
    return true;
}

void DrawTextOutlined(Gdiplus::Graphics& graphics, const std::wstring& text,
    const Gdiplus::RectF& rect, Gdiplus::Font& font, Gdiplus::StringFormat& format,
    Gdiplus::Color foreground) {
    if (text.empty()) return;
    Gdiplus::SolidBrush shadow(Gdiplus::Color(230, 0, 0, 0));
    Gdiplus::SolidBrush brush(foreground);
    Gdiplus::RectF shadowRect = rect;
    shadowRect.X -= 1.0f;
    graphics.DrawString(text.c_str(), -1, &font, shadowRect, &format, &shadow);
    shadowRect.X += 2.0f;
    graphics.DrawString(text.c_str(), -1, &font, shadowRect, &format, &shadow);
    shadowRect.X -= 1.0f;
    shadowRect.Y -= 1.0f;
    graphics.DrawString(text.c_str(), -1, &font, shadowRect, &format, &shadow);
    shadowRect.Y += 2.0f;
    graphics.DrawString(text.c_str(), -1, &font, shadowRect, &format, &shadow);
    graphics.DrawString(text.c_str(), -1, &font, rect, &format, &brush);
}

void RenderMarkers(const std::vector<EntityMarker>& markers, BoxStyle style, int width, int height,
    bool showFovCircle, float fovRadius) {
    std::memset(g_surfaceBits, 0, static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);

    Gdiplus::Bitmap bitmap(width, height, width * 4, PixelFormat32bppPARGB,
        static_cast<BYTE*>(g_surfaceBits));
    Gdiplus::Graphics graphics(&bitmap);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);

    Gdiplus::Pen hostile(Gdiplus::Color(255, 90, 220, 150), 2.0f);
    Gdiplus::Pen friendly(Gdiplus::Color(255, 70, 160, 255), 2.0f);
    Gdiplus::Pen fovPen(Gdiplus::Color(210, 235, 235, 245), 1.4f);
    Gdiplus::FontFamily family(L"Segoe UI");
    Gdiplus::Font font(&family, 14.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::StringFormat format;
    format.SetAlignment(Gdiplus::StringAlignmentCenter);
    format.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    format.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);

    if (showFovCircle && std::isfinite(fovRadius) && fovRadius > 1.0f) {
        const Gdiplus::REAL diameter = std::min<Gdiplus::REAL>(
            fovRadius * 2.0f, static_cast<Gdiplus::REAL>(std::max(width, height) * 2));
        const Gdiplus::REAL centerX = static_cast<Gdiplus::REAL>(width) * 0.5f;
        const Gdiplus::REAL centerY = static_cast<Gdiplus::REAL>(height) * 0.5f;
        graphics.DrawEllipse(&fovPen, centerX - diameter * 0.5f, centerY - diameter * 0.5f, diameter, diameter);
    }

    for (const auto& marker : markers) {
        Gdiplus::Pen& pen = marker.friendly ? friendly : hostile;
        const Gdiplus::REAL left = static_cast<Gdiplus::REAL>(marker.bounds.left);
        const Gdiplus::REAL top = static_cast<Gdiplus::REAL>(marker.bounds.top);
        const Gdiplus::REAL boxWidth = static_cast<Gdiplus::REAL>(marker.bounds.right - marker.bounds.left);
        const Gdiplus::REAL boxHeight = static_cast<Gdiplus::REAL>(marker.bounds.bottom - marker.bounds.top);

        if (style == BoxStyle::TwoD || marker.use2D) {
            graphics.DrawRectangle(&pen, left, top, boxWidth, boxHeight);
        } else {
            for (std::size_t point = 0; point + 1 < marker.edgeCount; point += 2) {
                graphics.DrawLine(&pen,
                    static_cast<Gdiplus::REAL>(marker.edges[point].x),
                    static_cast<Gdiplus::REAL>(marker.edges[point].y),
                    static_cast<Gdiplus::REAL>(marker.edges[point + 1].x),
                    static_cast<Gdiplus::REAL>(marker.edges[point + 1].y));
            }
        }

        if (marker.showLabel) {
            std::wstring label = marker.name;
            if (!marker.details.empty()) label += L"  |  " + marker.details;
            Gdiplus::RectF labelRect(
                left - 180.0f,
                top - 23.0f,
                std::max(360.0f, boxWidth + 360.0f),
                20.0f);
            DrawTextOutlined(graphics, label, labelRect, font, format,
                marker.friendly ? Gdiplus::Color(255, 110, 190, 255) : Gdiplus::Color(255, 242, 246, 255));
        }
    }
}

LRESULT CALLBACK OverlayProcedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_PAINT) {
        ValidateRect(window, nullptr);
        return 0;
    }
    if (message == WM_DESTROY) {
        if (g_surfaceDc && g_previousBitmap) SelectObject(g_surfaceDc, g_previousBitmap);
        if (g_surfaceBitmap) DeleteObject(g_surfaceBitmap);
        if (g_surfaceDc) DeleteDC(g_surfaceDc);
        g_surfaceDc = nullptr;
        g_surfaceBitmap = nullptr;
        g_previousBitmap = nullptr;
        g_surfaceBits = nullptr;
        g_surfaceWidth = 0;
        g_surfaceHeight = 0;
        if (g_gdiplusToken) Gdiplus::GdiplusShutdown(g_gdiplusToken);
        g_gdiplusToken = 0;
        g_windowVisible = false;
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

    Gdiplus::GdiplusStartupInput startupInput;
    if (Gdiplus::GdiplusStartup(&g_gdiplusToken, &startupInput, nullptr) != Gdiplus::Ok) return false;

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

    if (!window) {
        Gdiplus::GdiplusShutdown(g_gdiplusToken);
        g_gdiplusToken = 0;
        return false;
    }

    return true;
}

void UpdateOverlayWindow(HWND window, const RECT& bounds, const std::vector<EntityMarker>& markers, bool visible, BoxStyle style, bool showFovCircle, float fovRadius) {
    if (!window) return;

    const int width = bounds.right - bounds.left;
    const int height = bounds.bottom - bounds.top;
    if (!visible || width <= 0 || height <= 0) {
        if (g_windowVisible) ShowWindow(window, SW_HIDE);
        g_windowVisible = false;
        return;
    }

    if (!EnsureSurface(width, height)) return;
    const auto drawStart = std::chrono::steady_clock::now();
    RenderMarkers(markers, style, width, height, showFovCircle, fovRadius);
    const double drawMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - drawStart).count();
    if (drawMs > 2.0) LogOverlayStage("draw", drawMs);

    const auto windowStart = std::chrono::steady_clock::now();
    POINT destination{bounds.left, bounds.top};
    POINT source{0, 0};
    SIZE size{width, height};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    HDC screenDc = GetDC(nullptr);
    if (!screenDc) return;

    const BOOL updated = UpdateLayeredWindow(window, screenDc, &destination, &size,
        g_surfaceDc, &source, 0, &blend, ULW_ALPHA);
    ReleaseDC(nullptr, screenDc);
    const double windowMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - windowStart).count();
    if (windowMs > 2.0) LogOverlayStage("window_update", windowMs);

    if (updated) {
        if (!g_windowVisible) {
            ShowWindow(window, SW_SHOWNOACTIVATE);
            g_windowVisible = true;
        }
        DwmFlush();
    }
}
