#include "bq/schema/Definitions.h"

#include <nlohmann/json.hpp>

#include <set>

namespace bq {

std::optional<u32> parseColor(std::string_view s) {
    if (s.size() != 7 && s.size() != 9) return std::nullopt;
    if (s[0] != '#') return std::nullopt;
    u32 v = 0;
    for (size_t i = 1; i < s.size(); ++i) {
        const char c = s[i];
        u32 d;
        if (c >= '0' && c <= '9') d = static_cast<u32>(c - '0');
        else if (c >= 'a' && c <= 'f') d = static_cast<u32>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = static_cast<u32>(c - 'A' + 10);
        else return std::nullopt;
        v = (v << 4) | d;
    }
    if (s.size() == 7) v = (v << 8) | 0xFFu;
    return v;
}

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
    try {
        if (j.contains("network")) {
            const auto& n = j["network"];
            c.network.aoiRadius = n.value("aoi_radius", c.network.aoiRadius);
            c.network.snapshotBudgetBytes = n.value("snapshot_budget_bytes", c.network.snapshotBudgetBytes);
            c.network.streamRadiusMax = n.value("stream_radius_max", c.network.streamRadiusMax);
            c.network.simRadius = n.value("sim_radius", c.network.simRadius);
            c.network.streamBudgetBytes = n.value("stream_budget_bytes", c.network.streamBudgetBytes);
            c.network.auditIntervalSeconds = n.value("audit_interval_seconds", c.network.auditIntervalSeconds);
            c.network.spawnRadius = n.value("spawn_radius", c.network.spawnRadius);
        }
        if (j.contains("load_test")) {
            const auto& l = j["load_test"];
            c.loadTest.tickAvgMs = l.value("tick_avg_ms", c.loadTest.tickAvgMs);
            c.loadTest.tickP99Ms = l.value("tick_p99_ms", c.loadTest.tickP99Ms);
            c.loadTest.downKBps = l.value("down_kbps", c.loadTest.downKBps);
            c.loadTest.upKBps = l.value("up_kbps", c.loadTest.upKBps);
            c.loadTest.clientFrameP99Ms = l.value("client_frame_p99_ms", c.loadTest.clientFrameP99Ms);
        }
    } catch (const nlohmann::json::exception& e) {
        if (error) *error = std::string("game.json: ") + e.what();
        return std::nullopt;
    }
    if (c.network.aoiRadius < 16.0f || c.network.aoiRadius > 512.0f || c.network.snapshotBudgetBytes < 64 ||
        c.network.streamRadiusMax < 2 || c.network.streamRadiusMax > 24 || c.network.simRadius < 1 || c.network.simRadius > 6) {
        if (error) *error = "game.json: network settings out of range (aoi_radius 16..512, snapshot_budget_bytes >= 64, "
                            "stream_radius_max 2..24, sim_radius 1..6)";
        return std::nullopt;
    }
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
    for (const auto& b : j["blocks"]) try {
        BlockDef d;
        if (!b.contains("id") || !b["id"].is_number_unsigned() || !b.contains("name") || !b["name"].is_string()) {
            res.errors.push_back("block needs unsigned 'id' and string 'name'");
            continue;
        }
        const auto id = b["id"].get<u32>();
        d.name = b["name"].get<std::string>();
        // 4095 is reserved for the stamp "keep terrain" sentinel (ADR-0008).
        if (id >= kMaxMaterial) { res.errors.push_back(d.name + ": id must be below 4095 (12-bit range, 4095 reserved)"); continue; }
        d.id = static_cast<MaterialId>(id);
        d.solid = b.value("solid", d.solid);
        d.allowPartial = b.value("allow_partial", d.allowPartial);
        d.allowRamp = b.value("allow_ramp", d.allowRamp);
        if (b.contains("debug_color")) {
            const auto& c = b["debug_color"];
            if (c.is_string()) {
                auto parsed = parseColor(c.get<std::string>());
                if (!parsed) { res.errors.push_back(d.name + ": debug_color must be \"#RRGGBB\" or \"#RRGGBBAA\""); continue; }
                d.debugColor = *parsed;
            } else {
                d.debugColor = c.get<u32>();
            }
        }
        d.tintNoise = b.value("tint_noise", d.tintNoise);
        const std::string render = b.value("render", std::string(d.id == 0 ? "none" : "cube"));
        if (render == "cube") d.render = BlockRender::Cube;
        else if (render == "post") d.render = BlockRender::Post;
        else if (render == "none") d.render = BlockRender::None;
        else { res.errors.push_back(d.name + ": render must be cube, post or none"); continue; }
        if (b.contains("post_size") && b["post_size"].is_array() && b["post_size"].size() == 2) {
            d.postWidth = b["post_size"][0].get<float>();
            d.postHeight = b["post_size"][1].get<float>();
        }
        if (d.tintNoise < 0.0f || d.tintNoise > 0.5f) { res.errors.push_back(d.name + ": tint_noise must be 0..0.5"); continue; }
        if (b.contains("light")) {
            const auto& l = b["light"];
            if (!l.is_object()) { res.errors.push_back(d.name + ": light must be an object"); continue; }
            BlockLight light;
            if (l.contains("color")) {
                const auto& c = l["color"];
                if (!c.is_array() || c.size() != 3) { res.errors.push_back(d.name + ": light.color must be [r,g,b]"); continue; }
                for (size_t i = 0; i < 3; ++i) light.color[i] = c[i].get<float>();
            }
            light.radius = l.value("radius", light.radius);
            light.intensity = l.value("intensity", light.intensity);
            light.flicker = l.value("flicker", light.flicker);
            if (light.radius <= 0.0f || light.radius > 32.0f) { res.errors.push_back(d.name + ": light.radius must be 0..32"); continue; }
            d.light = light;
        }
        if (!seenIds.insert(d.id).second) { res.errors.push_back(d.name + ": duplicate id"); continue; }
        if (!seenNames.insert(d.name).second) { res.errors.push_back(d.name + ": duplicate name"); continue; }
        res.items.push_back(std::move(d));
    } catch (const nlohmann::json::exception& e) {
        res.errors.push_back(std::string("block has a field of the wrong type: ") + e.what());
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
