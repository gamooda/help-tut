#pragma once

#include <cstdint>
#include <string>

struct Config {
    std::wstring moduleName = L"client.dll";
    std::uint64_t entityListOffset = 0;
    std::uint64_t viewMatrixOffset = 0;
    std::uint64_t entityStride = 4;
    std::uint64_t entityPointerOffset = 0;
    std::uint64_t npcFlagOffset = 0;
    std::uint64_t npcFlagMask = 0;
    std::uint64_t originOffset = 0;
    std::uint32_t maxEntities = 0;
    std::uint32_t pointerSize = 4;
    float npcHeight = 72.0f;
    float maxDistance = 5000.0f;
    bool patternScanEnabled = false;
    std::string entityListPattern;
    std::string viewMatrixPattern;
    std::int64_t entityListPatternAdjustment = 0;
    std::int64_t viewMatrixPatternAdjustment = 0;
};

bool LoadConfig(const std::wstring& path, Config& config);
bool OffsetsConfigured(const Config& config);
