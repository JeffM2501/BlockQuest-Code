#include "bq/worldgen/WorldGenData.h"

#include "bq/schema/Definitions.h"
#include "bq/world/BlockRegistry.h"

#include <nlohmann/json.hpp>

#include <set>

namespace bq {

std::optional<GenParams> parseGenParams(std::string_view jsonText, std::string* error) {
    auto j = nlohmann::json::parse(jsonText, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        if (error) *error = "world.json: invalid JSON";
        return std::nullopt;
    }
    try {
        GenParams p;
        p.seaLevel = j.value("sea_level", p.seaLevel);
        p.climateScale = j.value("climate_scale", p.climateScale);
        p.biomeBlend = j.value("biome_blend", p.biomeBlend);
        p.rollScale = j.value("roll_scale", p.rollScale);
        p.detailScale = j.value("detail_scale", p.detailScale);
        p.ridgeScale = j.value("ridge_scale", p.ridgeScale);
        p.partialMaxSlope = j.value("partial_max_slope", p.partialMaxSlope);
        p.rampMaxSlope = j.value("ramp_max_slope", p.rampMaxSlope);
        p.stone = j.value("stone", p.stone);
        p.poiRegionSize = j.value("poi_region_size", p.poiRegionSize);
        p.poiDensity = j.value("poi_density", p.poiDensity);
        if (j.contains("caves")) {
            const auto& c = j["caves"];
            p.caves.enabled = c.value("enabled", p.caves.enabled);
            p.caves.scale = c.value("scale", p.caves.scale);
            p.caves.threshold = c.value("threshold", p.caves.threshold);
            p.caves.minDepth = c.value("min_depth", p.caves.minDepth);
            p.caves.floorY = c.value("floor_y", p.caves.floorY);
        }
        std::string bad;
        if (p.climateScale <= 0 || p.rollScale <= 0 || p.detailScale <= 0 || p.ridgeScale <= 0) bad = "scales must be > 0";
        else if (p.biomeBlend <= 0) bad = "biome_blend must be > 0";
        else if (p.partialMaxSlope <= 0 || p.rampMaxSlope < p.partialMaxSlope) bad = "need 0 < partial_max_slope <= ramp_max_slope";
        else if (p.poiRegionSize < 64 || p.poiRegionSize > 1024) bad = "poi_region_size must be 64..1024";
        else if (p.poiDensity < 0 || p.poiDensity > 1) bad = "poi_density must be 0..1";
        else if (p.caves.scale <= 0 || p.caves.minDepth < 1) bad = "caves.scale > 0 and caves.min_depth >= 1 required";
        if (!bad.empty()) {
            if (error) *error = "world.json: " + bad;
            return std::nullopt;
        }
        return p;
    } catch (const nlohmann::json::exception& e) {
        if (error) *error = std::string("world.json: ") + e.what();
        return std::nullopt;
    }
}

std::optional<std::vector<BiomeDef>> parseBiomes(std::string_view jsonText, std::string* error) {
    auto j = nlohmann::json::parse(jsonText, nullptr, false);
    if (j.is_discarded() || !j.contains("biomes") || !j["biomes"].is_array() || j["biomes"].empty()) {
        if (error) *error = "biomes.json: expected { \"biomes\": [ ... ] } with at least one biome";
        return std::nullopt;
    }
    std::vector<BiomeDef> out;
    std::set<std::string> names;
    try {
        for (const auto& b : j["biomes"]) {
            BiomeDef d;
            d.name = b.at("name").get<std::string>();
            if (!names.insert(d.name).second) {
                if (error) *error = "biomes.json: duplicate biome " + d.name;
                return std::nullopt;
            }
            const auto& climate = b.at("climate");
            d.temperature = climate.at(0).get<float>();
            d.moisture = climate.at(1).get<float>();
            if (b.contains("map_color")) {
                const auto& c = b["map_color"];
                auto parsed = c.is_string() ? parseColor(c.get<std::string>()) : std::optional<u32>(c.get<u32>());
                if (!parsed) {
                    if (error) *error = "biomes.json: " + d.name + ": map_color must be \"#RRGGBB\"";
                    return std::nullopt;
                }
                d.mapColor = *parsed;
            }
            d.baseHeight = b.value("base_height", d.baseHeight);
            d.rollAmp = b.value("roll_amp", d.rollAmp);
            d.detailAmp = b.value("detail_amp", d.detailAmp);
            d.ridgeAmp = b.value("ridge_amp", d.ridgeAmp);
            d.surface = b.value("surface", d.surface);
            d.subsurface = b.value("subsurface", d.subsurface);
            d.subsurfaceDepth = b.value("subsurface_depth", d.subsurfaceDepth);
            d.treeDensity = b.value("tree_density", d.treeDensity);
            d.treeLog = b.value("tree_log", d.treeLog);
            d.treeLeaves = b.value("tree_leaves", d.treeLeaves);
            if (d.treeDensity < 0 || d.treeDensity > 0.1f) {
                if (error) *error = "biomes.json: " + d.name + ": tree_density must be 0..0.1";
                return std::nullopt;
            }
            out.push_back(std::move(d));
        }
    } catch (const nlohmann::json::exception& e) {
        if (error) *error = std::string("biomes.json: ") + e.what();
        return std::nullopt;
    }
    return out;
}

bool WorldGenData::resolve(const BlockRegistry& blocks, std::string* error) {
    auto need = [&](const std::string& name, MaterialId& out, const std::string& who) {
        auto id = blocks.find(name);
        if (!id) {
            if (error) *error = who + ": unknown block '" + name + "'";
            return false;
        }
        out = *id;
        return true;
    };
    if (!need(params.stone, params.stoneId, "world.json stone")) return false;
    for (auto& b : biomes) {
        if (!need(b.surface, b.surfaceId, "biome " + b.name)) return false;
        if (!need(b.subsurface, b.subsurfaceId, "biome " + b.name)) return false;
        if (b.treeDensity > 0) {
            if (!need(b.treeLog, b.treeLogId, "biome " + b.name)) return false;
            if (!need(b.treeLeaves, b.treeLeavesId, "biome " + b.name)) return false;
        }
    }
    return true;
}

} // namespace bq
