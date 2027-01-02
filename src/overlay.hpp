#pragma once

#include "process.hpp"

#include <windows.h>
#include <vector>

enum class BoxStyle {
    TwoD,
    ThreeD
};

bool CreateOverlayWindow(HINSTANCE instance, HWND& window);
void UpdateOverlayWindow(HWND window, const RECT& bounds, const std::vector<EntityMarker>& markers, bool visible, BoxStyle style, bool showFovCircle, float fovRadius);
