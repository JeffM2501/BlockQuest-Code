#include "bq/schema/Definitions.h"

#include <nlohmann/json.hpp>

#include <set>

namespace bq {

std::optional<EquipSlot> equipSlotFromString(std::string_view s) {
    if (s == "none") return EquipSlot::None;
    if (s == "weapon") return EquipSlot::Weapon;
    if (s == "offhand") return EquipSlot::Offhand;
    if (s == "helm") return EquipSlot::Helm;
    if (s == "chest") return EquipSlot::Chest;
    if (s == "legs") return EquipSlot::Legs;
    if (s == "boots") return EquipSlot::Boots;
    if (s == "ring") return EquipSlot::Ring;
    if (s == "amulet") return EquipSlot::Amulet;
    return std::nullopt;
}

std::optional<GameConfig> parseGameConfig(std::string_view jsonText, std::string* error) {
    auto j = nlohmann::json::parse(jsonText, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        if (error) *error = "game.json: invalid JSON";
        return std::nullopt;
    }
    GameConfig c;
    c.name = j.value("name", c.name);
    c.protocolVersion = j.value("protocol_version", c.protocolVersion);
    c.defaultPort = j.value("default_port", c.defaultPort);
    c.maxPlayers = j.value("max_players", c.maxPlayers);
    c.tickRate = j.value("tick_rate", c.tickRate);
    c.worldSeed = j.value("world_seed", c.worldSeed);
    if (c.tickRate == 0 || c.maxPlayers == 0) {
        if (error) *error = "game.json: tick_rate and max_players must be > 0";
        return std::nullopt;
    }
    return c;
}

ParseResult<BlockDef> parseBlockDefs(std::string_view jsonText) {
    ParseResult<BlockDef> res;
    auto j = nlohmann::json::parse(jsonText, nullptr, false);
    if (j.is_discarded() || !j.contains("blocks") || !j["blocks"].is_array()) {
        res.errors.push_back("expected { \"blocks\": [...] }");
        return res;
    }
    std::set<MaterialId> seenIds;
    std::set<std::string> seenNames;
    for (const auto& b : j["blocks"]) {
        BlockDef d;
        if (!b.contains("id") || !b["id"].is_number_unsigned() || !b.contains("name") || !b["name"].is_string()) {
            res.errors.push_back("block needs unsigned 'id' and string 'name'");
            continue;
        }
        const auto id = b["id"].get<u32>();
        d.name = b["name"].get<std::string>();
        if (id > kMaxMaterial) { res.errors.push_back(d.name + ": id exceeds 12-bit material range"); continue; }
        d.id = static_cast<MaterialId>(id);
        d.solid = b.value("solid", d.solid);
        d.allowPartial = b.value("allow_partial", d.allowPartial);
        d.allowRamp = b.value("allow_ramp", d.allowRamp);
        d.debugColor = b.value("debug_color", d.debugColor);
        if (!seenIds.insert(d.id).second) { res.errors.push_back(d.name + ": duplicate id"); continue; }
        if (!seenNames.insert(d.name).second) { res.errors.push_back(d.name + ": duplicate name"); continue; }
        res.items.push_back(std::move(d));
    }
    return res;
}

ParseResult<ItemDef> parseItemDefs(std::string_view jsonText) {
    ParseResult<ItemDef> res;
    auto j = nlohmann::json::parse(jsonText, nullptr, false);
    if (j.is_discarded() || !j.contains("items") || !j["items"].is_array()) {
        res.errors.push_back("expected { \"items\": [...] }");
        return res;
    }
    std::set<std::string> seen;
    for (const auto& it : j["items"]) {
        ItemDef d;
        if (!it.contains("id") || !it["id"].is_string()) { res.errors.push_back("item needs string 'id'"); continue; }
        d.id = it["id"].get<std::string>();
        d.name = it.value("name", d.id);
        auto slot = equipSlotFromString(it.value("slot", std::string("none")));
        if (!slot) { res.errors.push_back(d.id + ": unknown slot"); continue; }
        d.slot = *slot;
        d.tier = it.value("tier", d.tier);
        if (it.contains("stats") && it["stats"].is_object())
            for (const auto& [k, v] : it["stats"].items())
                if (v.is_number()) d.stats[k] = v.get<float>();
        if (it.contains("parts") && it["parts"].is_array())
            for (const auto& p : it["parts"])
                if (p.is_string()) d.parts.push_back(p.get<std::string>());
        d.script = it.value("script", std::string());
        if (!seen.insert(d.id).second) { res.errors.push_back(d.id + ": duplicate id"); continue; }
        res.items.push_back(std::move(d));
    }
    return res;
}

} // namespace bq
