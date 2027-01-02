#include "config.hpp"

#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <cctype>
#include <algorithm>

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

std::vector<std::uint64_t> ReadNumberArray(const std::string& json, const std::string& key) {
    std::vector<std::uint64_t> values;
    const std::string token = "\"" + key + "\"";
    const auto keyPosition = json.find(token);
    if (keyPosition == std::string::npos) return values;
    const auto start = json.find('[', keyPosition + token.size());
    const auto end = start == std::string::npos ? std::string::npos : json.find(']', start + 1);
    if (start == std::string::npos || end == std::string::npos) return values;
    std::stringstream stream(json.substr(start + 1, end - start - 1));
    std::string item;
    while (std::getline(stream, item, ',')) {
        try {
            std::size_t first = 0;
            while (first < item.size() && (std::isspace(static_cast<unsigned char>(item[first])) || item[first] == '"')) ++first;
            std::size_t last = item.size();
            while (last > first && (std::isspace(static_cast<unsigned char>(item[last - 1])) || item[last - 1] == '"')) --last;
            if (first == last) continue;
            values.push_back(std::stoull(item.substr(first, last - first), nullptr, 0));
        } catch (...) {
            return {};
        }
    }
    return values;
}

std::wstring ReadWideString(const std::string& json, const std::string& key, const std::wstring& fallback) {
    const auto value = ReadValue(json, key);
    return value.empty() ? fallback : std::wstring(value.begin(), value.end());
}
}

bool LoadConfig(const std::wstring& path, Config& config) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    const std::string json((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

    config.clientModuleName = ReadWideString(json, "client_module", config.clientModuleName);
    config.engineModuleName = ReadWideString(json, "engine_module", config.engineModuleName);
    config.entityArrayRva = Number(ReadValue(json, "entity_array_rva"), config.entityArrayRva);
    config.highestEntityIndexRva = Number(ReadValue(json, "highest_entity_index_rva"), config.highestEntityIndexRva);
    config.entityStride = Number(ReadValue(json, "entity_stride"), config.entityStride);
    config.entityPointerOffset = Number(ReadValue(json, "entity_pointer_offset"), config.entityPointerOffset);
    config.maxEntityIndex = static_cast<std::uint32_t>(Number(ReadValue(json, "max_entity_index"), config.maxEntityIndex));
    config.originOffset = Number(ReadValue(json, "origin_offset"), config.originOffset);
    config.collisionMinsOffset = Number(ReadValue(json, "collision_mins_offset"), config.collisionMinsOffset);
    config.collisionMaxsOffset = Number(ReadValue(json, "collision_maxs_offset"), config.collisionMaxsOffset);
    config.teamOffset = Number(ReadValue(json, "team_offset"), config.teamOffset);
    config.lifeStateOffset = Number(ReadValue(json, "life_state_offset"), config.lifeStateOffset);
    config.activeWeaponOffset = Number(ReadValue(json, "active_weapon_offset"), config.activeWeaponOffset);
    config.clientInterfaceRegistryRva = Number(ReadValue(json, "client_interface_registry_rva"), config.clientInterfaceRegistryRva);
    config.engineViewRootRva = Number(ReadValue(json, "engine_view_root_rva"), config.engineViewRootRva);
    config.viewRootVtableCheckOffset = Number(ReadValue(json, "view_root_vtable_check_offset"), config.viewRootVtableCheckOffset);
    config.viewRootExpectedMethodRva = Number(ReadValue(json, "view_root_expected_method_rva"), config.viewRootExpectedMethodRva);
    config.viewCountOffset = Number(ReadValue(json, "view_count_offset"), config.viewCountOffset);
    config.viewArrayPointerOffset = Number(ReadValue(json, "view_array_pointer_offset"), config.viewArrayPointerOffset);
    config.viewSingleMatrixOffset = Number(ReadValue(json, "view_single_matrix_offset"), config.viewSingleMatrixOffset);
    config.viewRecordStride = Number(ReadValue(json, "view_record_stride"), config.viewRecordStride);
    config.viewMatrixArrayAdjustment = SignedNumber(ReadValue(json, "view_matrix_array_adjustment"), config.viewMatrixArrayAdjustment);
    config.hostileNpcVtableRvas = ReadNumberArray(json, "hostile_npc_vtable_rvas");
    config.friendlyNpcVtableRvas = ReadNumberArray(json, "friendly_npc_vtable_rvas");
    config.weaponVtableRvas = ReadNumberArray(json, "weapon_vtable_rvas");
    config.maxDistance = FloatNumber(ReadValue(json, "max_distance"), config.maxDistance);
    config.showFriendlyNpc = ReadValue(json, "show_friendly") == "true";
    config.internalVisible = ReadValue(json, "internal_visible") != "false";
    config.boxStyle = static_cast<std::int32_t>(Number(ReadValue(json, "box_style"), config.boxStyle));
    config.hotkey = static_cast<std::int32_t>(Number(ReadValue(json, "hotkey"), config.hotkey));
    config.renderMode = static_cast<std::int32_t>(Number(ReadValue(json, "render_mode"), config.renderMode));
    config.autoBhop = ReadValue(json, "auto_bhop") == "true";
    config.aimbotEnabled = ReadValue(json, "aimbot_enabled") == "true";
    config.aimFov = std::clamp(FloatNumber(ReadValue(json, "aim_fov"), config.aimFov), 0.0f, 180.0f);
    const auto showFovValue = ReadValue(json, "show_fov_circle");
    if (!showFovValue.empty()) config.showFovCircle = showFovValue == "true";
    config.aimTarget = static_cast<std::int32_t>(std::clamp<std::uint64_t>(
        Number(ReadValue(json, "aim_target"), static_cast<std::uint64_t>(config.aimTarget)), 0, 1));
    config.aimOnFire = ReadValue(json, "aim_on_fire") != "false";
    return true;
}

bool OffsetsConfigured(const Config& config) {
    return !config.clientModuleName.empty() &&
           !config.engineModuleName.empty() &&
           config.entityArrayRva != 0 &&
           config.highestEntityIndexRva != 0 &&
           config.entityStride == 0x10 &&
           config.maxEntityIndex > 0 &&
           config.originOffset != 0 &&
           config.collisionMinsOffset != 0 &&
           config.collisionMaxsOffset != 0 &&
           config.teamOffset != 0 &&
           config.lifeStateOffset != 0 &&
           config.activeWeaponOffset != 0 &&
           config.clientInterfaceRegistryRva != 0 &&
           config.engineViewRootRva != 0 &&
           config.viewRootExpectedMethodRva != 0 &&
           config.viewCountOffset != 0 &&
           config.viewArrayPointerOffset != 0 &&
           config.viewSingleMatrixOffset != 0 &&
           config.viewRecordStride != 0 &&
           !config.hostileNpcVtableRvas.empty() &&
           !config.friendlyNpcVtableRvas.empty() &&
           !config.weaponVtableRvas.empty();
}
