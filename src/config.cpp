#include "config.hpp"

#include <fstream>
#include <iterator>
#include <string>
#include <algorithm>
#include <cctype>

namespace {
std::string ReadValue(const std::string& json, const std::string& key) {
    const std::string token = "\"" + key + "\"";
    const auto keyPosition = json.find(token);
    if (keyPosition == std::string::npos) return {};
    const auto colon = json.find(':', keyPosition + token.size());
    if (colon == std::string::npos) return {};
    auto start = colon + 1;
    while (start < json.size() && std::isspace(static_cast<unsigned char>(json[start]))) ++start;
    if (start >= json.size()) return {};
    if (json[start] == '"') {
        const auto end = json.find('"', start + 1);
        if (end == std::string::npos) return {};
        return json.substr(start + 1, end - start - 1);
    }
    auto end = start;
    while (end < json.size() && json[end] != ',' && json[end] != '}' && !std::isspace(static_cast<unsigned char>(json[end]))) ++end;
    return json.substr(start, end - start);
}

std::uint64_t Number(const std::string& value, std::uint64_t fallback) {
    if (value.empty()) return fallback;
    try {
        return std::stoull(value, nullptr, 0);
    } catch (...) {
        return fallback;
    }
}

std::int64_t SignedNumber(const std::string& value, std::int64_t fallback) {
    if (value.empty()) return fallback;
    try {
        return std::stoll(value, nullptr, 0);
    } catch (...) {
        return fallback;
    }
}

float FloatNumber(const std::string& value, float fallback) {
    if (value.empty()) return fallback;
    try {
        return std::stof(value);
    } catch (...) {
        return fallback;
    }
}

bool Boolean(const std::string& value, bool fallback) {
    if (value == "true") return true;
    if (value == "false") return false;
    return fallback;
}
}

bool LoadConfig(const std::wstring& path, Config& config) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    const std::string json((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const auto module = ReadValue(json, "module_name");
    if (!module.empty()) config.moduleName.assign(module.begin(), module.end());
    config.entityListOffset = Number(ReadValue(json, "entity_list_offset"), config.entityListOffset);
    config.viewMatrixOffset = Number(ReadValue(json, "view_matrix_offset"), config.viewMatrixOffset);
    config.entityStride = Number(ReadValue(json, "entity_stride"), config.entityStride);
    config.entityPointerOffset = Number(ReadValue(json, "entity_pointer_offset"), config.entityPointerOffset);
    config.npcFlagOffset = Number(ReadValue(json, "npc_flag_offset"), config.npcFlagOffset);
    config.npcFlagMask = Number(ReadValue(json, "npc_flag_mask"), config.npcFlagMask);
    config.originOffset = Number(ReadValue(json, "origin_offset"), config.originOffset);
    config.maxEntities = static_cast<std::uint32_t>(Number(ReadValue(json, "max_entities"), config.maxEntities));
    config.pointerSize = static_cast<std::uint32_t>(Number(ReadValue(json, "pointer_size"), config.pointerSize));
    config.npcHeight = FloatNumber(ReadValue(json, "npc_height"), config.npcHeight);
    config.maxDistance = FloatNumber(ReadValue(json, "max_distance"), config.maxDistance);
    config.patternScanEnabled = Boolean(ReadValue(json, "pattern_scan_enabled"), config.patternScanEnabled);
    config.entityListPattern = ReadValue(json, "entity_list_pattern");
    config.viewMatrixPattern = ReadValue(json, "view_matrix_pattern");
    config.entityListPatternAdjustment = SignedNumber(ReadValue(json, "entity_list_pattern_adjustment"), config.entityListPatternAdjustment);
    config.viewMatrixPatternAdjustment = SignedNumber(ReadValue(json, "view_matrix_pattern_adjustment"), config.viewMatrixPatternAdjustment);
    return true;
}

bool OffsetsConfigured(const Config& config) {
    const bool hasEntityList = config.entityListOffset != 0 || (config.patternScanEnabled && !config.entityListPattern.empty());
    const bool hasViewMatrix = config.viewMatrixOffset != 0 || (config.patternScanEnabled && !config.viewMatrixPattern.empty());
    return hasEntityList &&
           hasViewMatrix &&
           config.npcFlagOffset != 0 &&
           config.npcFlagMask != 0 &&
           config.originOffset != 0 &&
           config.maxEntities > 0 &&
           config.entityStride > 0 &&
           (config.pointerSize == 4 || config.pointerSize == 8);
}
