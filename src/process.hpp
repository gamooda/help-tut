#pragma once

#include "config.hpp"

#include <windows.h>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

struct EntityMarker {
    RECT bounds{};
    std::wstring name;
    std::wstring details;
};

struct WorldNpc {
    std::array<float, 3> origin{};
    std::array<float, 3> mins{};
    std::array<float, 3> maxs{};
    std::wstring name;
    std::wstring weapon;
    std::int32_t health = 0;
    std::int32_t maxHealth = 0;
    std::int32_t armor = 0;
    bool hasHealth = false;
    bool hasMaxHealth = false;
    bool hasArmor = false;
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
bool ReadWorldToScreenMatrix(const ProcessState& state, const Config& config, float matrix[16]);
std::vector<WorldNpc> ReadHostileNpcs(const ProcessState& state, const Config& config);
std::vector<EntityMarker> ProjectNpcMarkers(const std::vector<WorldNpc>& entities, const float matrix[16], int width, int height);
