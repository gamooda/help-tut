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
    std::uintptr_t clientBase = 0;
    std::uint32_t clientSize = 0;
    std::uintptr_t engineBase = 0;
    std::uint32_t engineSize = 0;
    HWND gameWindow = nullptr;
    std::uint32_t targetPointerSize = 0;
    bool layoutValidated = false;
};

DWORD FindSynergyProcess(const Config& config);
bool AttachProcess(ProcessState& state, const Config& config);
void CloseProcess(ProcessState& state);
std::vector<EntityMarker> ReadNpcMarkers(const ProcessState& state, const Config& config, int width, int height);
