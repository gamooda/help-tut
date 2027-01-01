#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct Config {
    std::wstring clientModuleName = L"client.dll";
    std::wstring engineModuleName = L"engine.dll";
    std::uint64_t entityListInterfaceRva = 0;
    std::uint64_t entityArrayRva = 0;
    std::uint64_t highestEntityIndexRva = 0;
    std::uint64_t entityStride = 0;
    std::uint64_t entityPointerOffset = 0;
    std::uint64_t entityListVtableRva = 0;
    std::uint32_t entityGetEntityVtableSlot = 0;
    std::uint64_t entityGetEntityFunctionRva = 0;
    std::uint64_t originOffset = 0;
    std::uint32_t maxEntityIndex = 0;
    std::uint64_t engineClientObjectRva = 0;
    std::uint64_t engineClientVtableRva = 0;
    std::uint32_t worldToScreenVtableSlot = 0;
    std::uint64_t worldToScreenFunctionRva = 0;
    std::uint64_t viewRootGlobalRva = 0;
    std::uint64_t viewRootVtableCheckOffset = 0;
    std::uint64_t viewRootExpectedMethodRva = 0;
    std::uint64_t viewCountOffset = 0;
    std::uint64_t viewArrayPointerOffset = 0;
    std::uint64_t viewSingleMatrixOffset = 0;
    std::uint64_t viewRecordStride = 0;
    std::int64_t viewMatrixArrayAdjustment = 0;
    std::vector<std::uint64_t> npcVtableRvas;
    float npcHeight = 72.0f;
    float maxDistance = 5000.0f;
};

bool LoadConfig(const std::wstring& path, Config& config);
bool OffsetsConfigured(const Config& config);
