#include "bq/worldgen/WorldGenData.h"

#include "bq/core/Hash.h"
#include "bq/schema/Definitions.h"
#include "bq/world/BlockRegistry.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <set>

namespace bq
{

std::optional<GenParams> parseGenParams(std::string_view jsonText, std::string* error)
{
    auto j = nlohmann::json::parse(jsonText, nullptr, false);
    if (j.is_discarded() || !j.is_object())
    {
        if (error) *error = "world.json: invalid JSON";
        return std::nullopt;
    }
    try
    {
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
        if (j.contains("caves"))
        {
            const auto& c = j["caves"];
            p.caves.enabled = c.value("enabled", p.caves.enabled);
            p.caves.scale = c.value("scale", p.caves.scale);
            p.caves.threshold = c.value("threshold", p.caves.threshold);
            p.caves.minDepth = c.value("min_depth", p.caves.minDepth);
            p.caves.floorY = c.value("floor_y", p.caves.floorY);
        }
        if (j.contains("water"))
        {
            const auto& w = j["water"];
            auto& o = p.water;
            o.enabled = w.value("enabled", o.enabled);
            o.block = w.value("block", o.block);
            o.lakeBed = w.value("lake_bed", o.lakeBed);
            o.streamBed = w.value("stream_bed", o.streamBed);
            o.lakeRegion = w.value("lake_region", o.lakeRegion);
            o.lakeChance = w.value("lake_chance", o.lakeChance);
            if (w.contains("lake_radius"))
            {
                o.lakeRadiusMin = w["lake_radius"].at(0).get<float>();
                o.lakeRadiusMax = w["lake_radius"].at(1).get<float>();
            }
            if (w.contains("lake_depth"))
            {
                o.lakeDepthMin = w["lake_depth"].at(0).get<i32>();
                o.lakeDepthMax = w["lake_depth"].at(1).get<i32>();
            }
            o.lakeMaxRelief = w.value("lake_max_relief", o.lakeMaxRelief);
            o.rimWidth = w.value("rim_width", o.rimWidth);
            o.streamRegion = w.value("stream_region", o.streamRegion);
            o.streamChance = w.value("stream_chance", o.streamChance);
            o.springMinHeight = w.value("spring_min_height", o.springMinHeight);
            o.streamMaxLength = w.value("stream_max_length", o.streamMaxLength);
            o.streamWidth = w.value("stream_width", o.streamWidth);
            o.bankWidth = w.value("bank_width", o.bankWidth);
        }
        std::string bad;
        if (p.climateScale <= 0 || p.rollScale <= 0 || p.detailScale <= 0 || p.ridgeScale <= 0) bad = "scales must be > 0";
        else if (p.biomeBlend <= 0) bad = "biome_blend must be > 0";
        else if (p.partialMaxSlope <= 0 || p.rampMaxSlope < p.partialMaxSlope) bad = "need 0 < partial_max_slope <= ramp_max_slope";
        else if (p.poiRegionSize < 64 || p.poiRegionSize > 1024) bad = "poi_region_size must be 64..1024";
        else if (p.poiDensity < 0 || p.poiDensity > 1) bad = "poi_density must be 0..1";
        else if (p.caves.scale <= 0 || p.caves.minDepth < 1) bad = "caves.scale > 0 and caves.min_depth >= 1 required";
        else if (p.water.lakeRegion < 64 || p.water.lakeRegion > 1024 || p.water.streamRegion < 64 || p.water.streamRegion > 1024)
            bad = "water.lake_region and water.stream_region must be 64..1024";
        else if (p.water.lakeChance < 0 || p.water.lakeChance > 1 || p.water.streamChance < 0 || p.water.streamChance > 1)
            bad = "water.lake_chance and water.stream_chance must be 0..1";
        else if (p.water.lakeRadiusMin < 3 || p.water.lakeRadiusMax < p.water.lakeRadiusMin ||
            p.water.lakeRadiusMax * 1.3f + p.water.rimWidth + 6.0f > static_cast<float>(p.water.lakeRegion) * 0.5f)
            bad = "water.lake_radius must be [min, max] with 3 <= min <= max, and fit its region (max * 1.3 + rim_width + 6 <= lake_region / 2)";
        else if (p.water.lakeDepthMin < 1 || p.water.lakeDepthMax < p.water.lakeDepthMin || p.water.lakeDepthMax > 12)
            bad = "water.lake_depth must be [min, max] with 1 <= min <= max <= 12";
        else if (p.water.rimWidth < 2 || p.water.bankWidth < 1 || p.water.streamWidth < 0.5f || p.water.streamWidth > 4)
            bad = "water: rim_width >= 2, bank_width >= 1, stream_width 0.5..4";
        else if (p.water.streamMaxLength < 16 || p.water.streamMaxLength > 1024) bad = "water.stream_max_length must be 16..1024";
        if (!bad.empty())
        {
            if (error) *error = "world.json: " + bad;
            return std::nullopt;
        }
        return p;
    }
    catch (const nlohmann::json::exception& e)
    {
        if (error) *error = std::string("world.json: ") + e.what();
        return std::nullopt;
    }
}

std::optional<std::vector<BiomeDef>> parseBiomes(std::string_view jsonText, std::string* error)
{
    auto j = nlohmann::json::parse(jsonText, nullptr, false);
    if (j.is_discarded() || !j.contains("biomes") || !j["biomes"].is_array() || j["biomes"].empty())
    {
        if (error) *error = "biomes.json: expected { \"biomes\": [ ... ] } with at least one biome";
        return std::nullopt;
    }
    std::vector<BiomeDef> out;
    std::set<std::string> names;
    try
    {
        for (const auto& b : j["biomes"])
        {
            BiomeDef d;
            d.name = b.at("name").get<std::string>();
            if (!names.insert(d.name).second)
            {
                if (error) *error = "biomes.json: duplicate biome " + d.name;
                return std::nullopt;
            }
            const auto& climate = b.at("climate");
            d.temperature = climate.at(0).get<float>();
            d.moisture = climate.at(1).get<float>();
            if (b.contains("map_color"))
            {
                const auto& c = b["map_color"];
                auto parsed = c.is_string() ? parseColor(c.get<std::string>()) : std::optional<u32>(c.get<u32>());
                if (!parsed)
                {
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
            d.lakeWeight = b.value("lake_weight", d.lakeWeight);
            d.streamWeight = b.value("stream_weight", d.streamWeight);
            if (d.treeDensity < 0 || d.treeDensity > 0.1f)
            {
                if (error) *error = "biomes.json: " + d.name + ": tree_density must be 0..0.1";
                return std::nullopt;
            }
            out.push_back(std::move(d));
        }
    }
    catch (const nlohmann::json::exception& e)
    {
        if (error) *error = std::string("biomes.json: ") + e.what();
        return std::nullopt;
    }
    return out;
}

bool parseFeatures(std::string_view jsonText, WorldGenData& out, std::string* error)
{
    try
    {
        const auto j = nlohmann::json::parse(jsonText);
        out.lootChestBlock = j.value("loot_chest_block", std::string());
        for (const auto& f : j.value("features", nlohmann::json::array()))
        {
            FeatureDef d;
            d.name = f.at("name").get<std::string>();
            d.block = f.at("block").get<std::string>();
            const std::string pl = f.value("placement", std::string("ground"));
            if (pl == "ground") d.placement = FeaturePlacement::Ground;
            else if (pl == "replace_surface") d.placement = FeaturePlacement::ReplaceSurface;
            else if (pl == "embedded") d.placement = FeaturePlacement::Embedded;
            else if (pl == "cave_floor") d.placement = FeaturePlacement::CaveFloor;
            else
            {
                if (error) *error = "features.json " + d.name + ": placement must be ground, replace_surface, embedded or cave_floor";
                return false;
            }
            d.on = f.value("on", std::vector<std::string>{});
            d.biomes = f.value("biomes", std::vector<std::string>{});
            d.density = f.value("density", d.density);
            d.depth = f.value("depth", d.depth);
            if (d.on.empty() || d.density <= 0.0f || d.density > 1.0f || d.depth < 1 || d.depth > 128)
            {
                if (error) *error = "features.json " + d.name + ": needs `on` blocks, density 0..1, depth 1..128";
                return false;
            }
            d.salt = fnv1a64(d.name);
            out.features.push_back(std::move(d));
        }
    }
    catch (const nlohmann::json::exception& e)
    {
        if (error) *error = std::string("features.json: ") + e.what();
        return false;
    }
    return true;
}

bool WorldGenData::resolve(const BlockRegistry& blocks, std::string* error)
{
    auto need = [&](const std::string& name, MaterialId& out, const std::string& who)
    {
        auto id = blocks.find(name);
        if (!id)
        {
            if (error) *error = who + ": unknown block '" + name + "'";
            return false;
        }
        out = *id;
        return true;
    };
    if (!need(params.stone, params.stoneId, "world.json stone")) return false;
    if (params.water.enabled)
    {
        if (!need(params.water.block, params.water.waterId, "world.json water.block")) return false;
        if (!blocks.liquid(params.water.waterId))
        {
            if (error) *error = "world.json water.block: '" + params.water.block + "' is not a liquid block (render \"liquid\")";
            return false;
        }
        if (!need(params.water.lakeBed, params.water.lakeBedId, "world.json water.lake_bed")) return false;
        if (!need(params.water.streamBed, params.water.streamBedId, "world.json water.stream_bed")) return false;
    }
    for (auto& b : biomes)
    {
        if (!need(b.surface, b.surfaceId, "biome " + b.name)) return false;
        if (!need(b.subsurface, b.subsurfaceId, "biome " + b.name)) return false;
        if (b.treeDensity > 0)
        {
            if (!need(b.treeLog, b.treeLogId, "biome " + b.name)) return false;
            if (!need(b.treeLeaves, b.treeLeavesId, "biome " + b.name)) return false;
        }
    }
    if (!lootChestBlock.empty() && !need(lootChestBlock, lootChestId, "features.json loot_chest_block")) return false;
    for (auto& f : features)
    {
        if (!need(f.block, f.blockId, "feature " + f.name)) return false;
        f.onIds.clear();
        for (const auto& o : f.on)
        {
            MaterialId id = 0;
            if (!need(o, id, "feature " + f.name)) return false;
            f.onIds.push_back(id);
        }
        f.biomeIndices.clear();
        for (const auto& bn : f.biomes)
        {
            auto it = std::find_if(biomes.begin(), biomes.end(), [&](const BiomeDef& b)
            {
                return b.name == bn;
            });
            if (it == biomes.end())
            {
                if (error) *error = "feature " + f.name + ": unknown biome '" + bn + "'";
                return false;
            }
            f.biomeIndices.push_back(static_cast<u8>(it - biomes.begin()));
        }
    }
    return true;
}

} // namespace bq
