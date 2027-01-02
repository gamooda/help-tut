#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct Config {
    std::wstring clientModuleName = L"client.dll";
    std::wstring engineModuleName = L"engine.dll";
    std::uint64_t entityArrayRva = 0;
    std::uint64_t highestEntityIndexRva = 0;
    std::uint64_t entityStride = 0;
    std::uint64_t entityPointerOffset = 0;
    std::uint32_t maxEntityIndex = 0;
    std::uint64_t originOffset = 0;
    std::uint64_t collisionMinsOffset = 0;
    std::uint64_t collisionMaxsOffset = 0;
    std::uint64_t teamOffset = 0;
    std::uint64_t lifeStateOffset = 0;
    std::uint64_t activeWeaponOffset = 0;
    std::uint64_t clientInterfaceRegistryRva = 0;
    std::uint64_t engineViewRootRva = 0;
    std::uint64_t viewRootVtableCheckOffset = 0;
    std::uint64_t viewRootExpectedMethodRva = 0;
    std::uint64_t viewCountOffset = 0;
    std::uint64_t viewArrayPointerOffset = 0;
    std::uint64_t viewSingleMatrixOffset = 0;
    std::uint64_t viewRecordStride = 0;
    std::int64_t viewMatrixArrayAdjustment = 0;
    std::vector<std::uint64_t> hostileNpcVtableRvas;
    std::vector<std::uint64_t> friendlyNpcVtableRvas;
    std::vector<std::uint64_t> weaponVtableRvas;
    float maxDistance = 5000.0f;
    bool showFriendlyNpc = false;
    bool internalVisible = true;
    std::int32_t boxStyle = 1;
    std::int32_t hotkey = 0x77;
    std::int32_t renderMode = 0;
    bool autoBhop = false;
    bool aimbotEnabled = false;
    float aimFov = 12.0f;
    bool showFovCircle = false;
    std::int32_t aimTarget = 0;
    bool aimOnFire = true;
};

bool LoadConfig(const std::wstring& path, Config& config);
bool OffsetsConfigured(const Config& config);
