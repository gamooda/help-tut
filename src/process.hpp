#pragma once

#include "config.hpp"

#include <windows.h>
#include <cstdint>
#include <vector>
#include <string>

struct EntityMarker {
    RECT bounds{};
    std::wstring label;
};

struct ProcessState {
    HANDLE handle = nullptr;
    DWORD processId = 0;
    std::uintptr_t moduleBase = 0;
    std::uint32_t moduleSize = 0;
    HWND gameWindow = nullptr;
    std::uintptr_t resolvedEntityListOffset = 0;
    std::uintptr_t resolvedViewMatrixOffset = 0;
    bool offsetsResolved = false;
    std::uint32_t targetPointerSize = 0;
};

DWORD FindSynergyProcess(const std::wstring& moduleName);
bool AttachProcess(ProcessState& state, const Config& config);
void CloseProcess(ProcessState& state);
std::vector<EntityMarker> ReadNpcMarkers(const ProcessState& state, const Config& config, int width, int height);
