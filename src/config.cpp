#include "config.hpp"

#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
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
            const auto first = item.find_first_not_of(" \t\r\n\"");
            if (first == std::string::npos) continue;
            const auto last = item.find_last_not_of(" \t\r\n\"");
            values.push_back(std::stoull(item.substr(first, last - first + 1), nullptr, 0));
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
    config.entityListInterfaceRva = Number(ReadValue(json, "entity_list_interface_rva"), config.entityListInterfaceRva);
    config.entityArrayRva = Number(ReadValue(json, "entity_array_rva"), config.entityArrayRva);
    config.highestEntityIndexRva = Number(ReadValue(json, "highest_entity_index_rva"), config.highestEntityIndexRva);
    config.entityStride = Number(ReadValue(json, "entity_stride"), config.entityStride);
    config.entityPointerOffset = Number(ReadValue(json, "entity_pointer_offset"), config.entityPointerOffset);
    config.entityListVtableRva = Number(ReadValue(json, "entity_list_vtable_rva"), config.entityListVtableRva);
    config.entityGetEntityVtableSlot = static_cast<std::uint32_t>(Number(ReadValue(json, "entity_get_entity_vtable_slot"), config.entityGetEntityVtableSlot));
    config.entityGetEntityFunctionRva = Number(ReadValue(json, "entity_get_entity_function_rva"), config.entityGetEntityFunctionRva);
    config.originOffset = Number(ReadValue(json, "origin_offset"), config.originOffset);
    config.maxEntityIndex = static_cast<std::uint32_t>(Number(ReadValue(json, "max_entity_index"), config.maxEntityIndex));
    config.engineClientObjectRva = Number(ReadValue(json, "engine_client_object_rva"), config.engineClientObjectRva);
    config.engineClientVtableRva = Number(ReadValue(json, "engine_client_vtable_rva"), config.engineClientVtableRva);
    config.worldToScreenVtableSlot = static_cast<std::uint32_t>(Number(ReadValue(json, "world_to_screen_vtable_slot"), config.worldToScreenVtableSlot));
    config.worldToScreenFunctionRva = Number(ReadValue(json, "world_to_screen_function_rva"), config.worldToScreenFunctionRva);
    config.viewRootGlobalRva = Number(ReadValue(json, "view_root_global_rva"), config.viewRootGlobalRva);
    config.viewRootVtableCheckOffset = Number(ReadValue(json, "view_root_vtable_check_offset"), config.viewRootVtableCheckOffset);
    config.viewRootExpectedMethodRva = Number(ReadValue(json, "view_root_expected_method_rva"), config.viewRootExpectedMethodRva);
    config.viewCountOffset = Number(ReadValue(json, "view_count_offset"), config.viewCountOffset);
    config.viewArrayPointerOffset = Number(ReadValue(json, "view_array_pointer_offset"), config.viewArrayPointerOffset);
    config.viewSingleMatrixOffset = Number(ReadValue(json, "view_single_matrix_offset"), config.viewSingleMatrixOffset);
    config.viewRecordStride = Number(ReadValue(json, "view_record_stride"), config.viewRecordStride);
    config.viewMatrixArrayAdjustment = SignedNumber(ReadValue(json, "view_matrix_array_adjustment"), config.viewMatrixArrayAdjustment);
    config.npcVtableRvas = ReadNumberArray(json, "npc_vtable_rvas");
    config.npcHeight = FloatNumber(ReadValue(json, "npc_height"), config.npcHeight);
    config.maxDistance = FloatNumber(ReadValue(json, "max_distance"), config.maxDistance);
    return true;
}

bool OffsetsConfigured(const Config& config) {
    return !config.clientModuleName.empty() &&
           !config.engineModuleName.empty() &&
           config.entityListInterfaceRva != 0 &&
           config.entityArrayRva != 0 &&
           config.highestEntityIndexRva != 0 &&
           config.entityStride == 0x10 &&
           config.entityListVtableRva != 0 &&
           config.entityGetEntityFunctionRva != 0 &&
           config.originOffset != 0 &&
           config.maxEntityIndex <= 0xFFF &&
           config.engineClientObjectRva != 0 &&
           config.engineClientVtableRva != 0 &&
           config.worldToScreenFunctionRva != 0 &&
           config.viewRootGlobalRva != 0 &&
           config.viewRootExpectedMethodRva != 0 &&
           config.viewCountOffset != 0 &&
           config.viewArrayPointerOffset != 0 &&
           config.viewSingleMatrixOffset != 0 &&
           config.viewRecordStride != 0 &&
           !config.npcVtableRvas.empty();
}
