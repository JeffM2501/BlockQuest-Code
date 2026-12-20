#include "bq/worldgen/WorldGenData.h"

#include "bq/core/Hash.h"
#include "bq/schema/Definitions.h"
#include "bq/world/BlockRegistry.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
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
        p.biomeBuffer = j.value("biome_buffer", p.biomeBuffer);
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
            p.caves.region = c.value("region", p.caves.region);
            p.caves.edgeTaper = c.value("edge_taper", p.caves.edgeTaper);
            p.caves.minVolume = c.value("min_volume", p.caves.minVolume);
            p.caves.entranceMaxDepth = c.value("entrance_max_depth", p.caves.entranceMaxDepth);
            p.caves.spawnClearance = c.value("spawn_clearance", p.caves.spawnClearance);
            p.caves.maxEntrances = c.value("max_entrances", p.caves.maxEntrances);
            p.caves.minHeight = c.value("min_height", p.caves.minHeight);
        }
        if (j.contains("towns"))
        {
            const auto& t = j["towns"];
            p.towns.enabled = t.value("enabled", p.towns.enabled);
            p.towns.region = t.value("region", p.towns.region);
            p.towns.density = t.value("density", p.towns.density);
            p.towns.spawnClearance = t.value("spawn_clearance", p.towns.spawnClearance);
            p.towns.minDistance = t.value("min_distance", p.towns.minDistance);
        }
        if (j.contains("roads"))
        {
            const auto& r = j["roads"];
            auto& o = p.roads;
            o.enabled = r.value("enabled", o.enabled);
            o.block = r.value("block", o.block);
            if (r.contains("biome_blocks"))
                for (const auto& it : r["biome_blocks"].items()) o.biomeBlocks.emplace_back(it.key(), it.value().get<std::string>());
            o.halfWidth = r.value("half_width", o.halfWidth);
            o.band = r.value("band", o.band);
            o.maxGrade = r.value("max_grade", o.maxGrade);
            o.townLinks = r.value("town_links", o.townLinks);
            o.townReach = r.value("town_reach", o.townReach);
            if (r.contains("poi_types")) o.poiTypes = r["poi_types"].get<std::vector<std::string>>();
            o.poiReach = r.value("poi_reach", o.poiReach);
            o.bridgeMinWidth = r.value("bridge_min_width", o.bridgeMinWidth);
            o.maxBridge = r.value("max_bridge", o.maxBridge);
            o.clearance = r.value("clearance", o.clearance);
            o.deck = r.value("deck", o.deck);
            o.rail = r.value("rail", o.rail);
            o.pier = r.value("pier", o.pier);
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
        else if (p.biomeBuffer <= 0 || p.biomeBuffer > 1) bad = "biome_buffer must be > 0 and <= 1";
        else if (p.partialMaxSlope <= 0 || p.rampMaxSlope < p.partialMaxSlope) bad = "need 0 < partial_max_slope <= ramp_max_slope";
        else if (p.poiRegionSize < 64 || p.poiRegionSize > 1024) bad = "poi_region_size must be 64..1024";
        else if (p.poiDensity < 0 || p.poiDensity > 1) bad = "poi_density must be 0..1";
        else if (p.caves.scale <= 0 || p.caves.minDepth < 1) bad = "caves.scale > 0 and caves.min_depth >= 1 required";
        else if (p.caves.region < 64 || p.caves.region > 512 || p.caves.region % kChunkSize != 0)
            bad = "caves.region must be 64..512 and a multiple of 32";
        else if (p.caves.edgeTaper < 1 || p.caves.edgeTaper * 4 > static_cast<float>(p.caves.region)) bad = "caves.edge_taper must be 1..region / 4";
        else if (p.caves.minVolume < 1) bad = "caves.min_volume must be >= 1";
        else if (p.towns.region < 256 || p.towns.region > 4096 || p.towns.region % p.poiRegionSize != 0)
            bad = "towns.region must be 256..4096 and a multiple of poi_region_size";
        else if (p.towns.density < 0 || p.towns.density > 1 || p.towns.spawnClearance < 0 || p.towns.minDistance < 0 || p.towns.minDistance > 4096)
            bad = "towns.density must be 0..1, towns.spawn_clearance >= 0 and towns.min_distance 0..4096";
        else if (p.caves.spawnClearance < 0) bad = "caves.spawn_clearance must be >= 0";
        else if (p.caves.maxEntrances < 1 || p.caves.maxEntrances > 16) bad = "caves.max_entrances must be 1..16";
        else if (p.caves.minHeight < 2 || p.caves.minHeight > 8) bad = "caves.min_height must be 2..8";
        else if (p.caves.entranceMaxDepth < p.caves.minDepth || p.caves.entranceMaxDepth > 64)
            bad = "caves.entrance_max_depth must be min_depth..64";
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
        else if (p.roads.halfWidth < 0.5f || p.roads.halfWidth > 4.0f || p.roads.band < 1.0f || p.roads.band > 16.0f)
            bad = "roads.half_width must be 0.5..4 and roads.band 1..16";
        else if (p.roads.maxGrade < 0.05f || p.roads.maxGrade > 1.0f) bad = "roads.max_grade must be 0.05..1";
        else if (p.roads.townLinks < 0 || p.roads.townLinks > 4 || p.roads.townReach < 0 || p.roads.townReach > 4096)
            bad = "roads.town_links must be 0..4 and roads.town_reach 0..4096";
        else if (p.roads.poiReach < 0 || p.roads.poiReach > 1024) bad = "roads.poi_reach must be 0..1024";
        else if (p.roads.bridgeMinWidth < 0 || p.roads.maxBridge < 4 || p.roads.maxBridge > 64 || p.roads.clearance < 0 || p.roads.clearance > 4)
            bad = "roads: bridge_min_width >= 0, max_bridge 4..64, clearance 0..4";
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

const BiomeMob* pickBiomeMob(const std::vector<BiomeMob>& list, float distance, float depth, double roll)
{
    double total = 0.0;
    for (const auto& m : list)
        if (m.fits(distance, depth)) total += static_cast<double>(m.weight);
    if (total <= 0.0) return nullptr;
    double left = std::clamp(roll, 0.0, 1.0) * total;
    const BiomeMob* last = nullptr;
    for (const auto& m : list)
    {
        if (!m.fits(distance, depth) || m.weight <= 0.0f) continue;
        last = &m;
        if ((left -= static_cast<double>(m.weight)) < 0.0) return &m;
    }
    return last; // a roll of 1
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
            if (b.contains("trees"))
            {
                if (!b["trees"].is_array())
                {
                    if (error) *error = "biomes.json: " + d.name + ": trees must be a list";
                    return std::nullopt;
                }
                for (const auto& t : b["trees"])
                {
                    TreeVariant tv;
                    const std::string st = t.value("style", std::string("oak"));
                    if (st == "oak") tv.style = TreeStyle::Oak;
                    else if (st == "pine") tv.style = TreeStyle::Pine;
                    else if (st == "spruce") tv.style = TreeStyle::Spruce;
                    else if (st == "beech") tv.style = TreeStyle::Beech;
                    else if (st == "maple") tv.style = TreeStyle::Maple;
                    else if (st == "eucalyptus") tv.style = TreeStyle::Eucalyptus;
                    else if (st == "scrub") tv.style = TreeStyle::Scrub;
                    else
                    {
                        if (error) *error = "biomes.json: " + d.name + ": unknown tree style '" + st + "'";
                        return std::nullopt;
                    }
                    tv.log = t.value("log", d.treeLog);
                    tv.leaves = t.value("leaves", d.treeLeaves);
                    tv.weight = t.value("weight", tv.weight);
                    if (t.contains("height"))
                    {
                        const auto& ht = t["height"];
                        if (ht.is_array() && ht.size() == 2)
                        {
                            tv.heightMin = ht[0].get<i32>();
                            tv.heightMax = ht[1].get<i32>();
                        }
                        else
                        {
                            tv.heightMin = tv.heightMax = ht.get<i32>();
                        }
                    }
                    if (tv.weight < 0.0f || tv.heightMin < 2 || tv.heightMax < tv.heightMin || tv.heightMax > 18)
                    {
                        if (error) *error = "biomes.json: " + d.name + ": tree weight must be >= 0 and height in 2..18";
                        return std::nullopt;
                    }
                    d.trees.push_back(std::move(tv));
                }
            }
            d.lakeWeight = b.value("lake_weight", d.lakeWeight);
            d.streamWeight = b.value("stream_weight", d.streamWeight);
            d.streamWidth = b.value("stream_width", d.streamWidth);
            d.streamDepth = b.value("stream_depth", d.streamDepth);
            d.streamMaxLength = b.value("stream_max_length", d.streamMaxLength);
            d.foliageDensity = b.value("foliage_density", d.foliageDensity);
            d.resourceDensity = b.value("resource_density", d.resourceDensity);
            d.stampDensity = b.value("stamp_density", d.stampDensity);
            d.townDensity = b.value("town_density", d.townDensity);
            d.neighbors = b.value("neighbors", d.neighbors);
            auto readMap = [&](const char* key, std::vector<std::pair<std::string, float>>& out)
            {
                if (!b.contains(key)) return true;
                if (!b[key].is_object()) return false;
                for (const auto& [k, v] : b[key].items())
                {
                    const float f = v.get<float>();
                    if (f < 0.0f) return false;
                    out.emplace_back(k, f);
                }
                return true;
            };
            std::string bad;
            if (d.treeDensity < 0 || d.treeDensity > 0.1f) bad = "tree_density must be 0..0.1";
            else if (d.lakeWeight < 0 || d.streamWeight < 0) bad = "lake_weight and stream_weight must be >= 0";
            else if (d.streamWidth > 0 && (d.streamWidth < 0.5f || d.streamWidth > 4)) bad = "stream_width must be 0.5..4 (or 0 for the world default)";
            else if (d.streamDepth < 1 || d.streamDepth > 4) bad = "stream_depth must be 1..4";
            else if (d.streamMaxLength > 0 && (d.streamMaxLength < 16 || d.streamMaxLength > 1024))
                bad = "stream_max_length must be 16..1024 (or 0 for the world default)";
            else if (d.foliageDensity < 0 || d.resourceDensity < 0 || d.stampDensity < 0)
                bad = "foliage_density, resource_density and stamp_density must be >= 0";
            else if (!readMap("feature_density", d.featureDensity)) bad = "feature_density must be { \"feature\": multiplier >= 0, ... }";
            else if (!readMap("stamp_weights", d.stampWeights)) bad = "stamp_weights must be { \"stamp\": multiplier >= 0, ... }";
            else if (d.townDensity < 0) bad = "town_density must be >= 0";
            else if (!readMap("town_weights", d.townWeights)) bad = "town_weights must be { \"town\": multiplier >= 0, ... }";
            if (bad.empty() && b.contains("mobs"))
            {
                const auto& mobs = b["mobs"];
                if (!mobs.is_object()) bad = "mobs must be { \"density\", \"surface\": [...], \"cave\": [...] }";
                else
                {
                    d.mobDensity = mobs.value("density", d.mobDensity);
                    if (d.mobDensity < 0.0f) bad = "mobs.density must be >= 0";
                    for (const auto& [key, list] : {std::pair<const char*, std::vector<BiomeMob>*>{"surface", &d.surfaceMobs}, {"cave", &d.caveMobs}})
                    {
                        if (!bad.empty() || !mobs.contains(key)) continue;
                        if (!mobs[key].is_array())
                        {
                            bad = std::string("mobs.") + key + " must be a list";
                            continue;
                        }
                        for (const auto& e : mobs[key])
                        {
                            BiomeMob m;
                            m.creature = e.value("creature", std::string());
                            m.weight = e.value("weight", m.weight);
                            if (e.contains("count"))
                            {
                                const auto& c = e["count"];
                                if (c.is_array() && c.size() == 2) m.countMin = c[0].get<i32>(), m.countMax = c[1].get<i32>();
                                else m.countMin = m.countMax = c.get<i32>();
                            }
                            m.minDistance = e.value("min_distance", m.minDistance); // Stage 14
                            m.minDepth = e.value("min_depth", m.minDepth);
                            if (m.creature.empty()) bad = std::string("mobs.") + key + ": an entry has no creature";
                            else if (m.minDistance < 0.0f || m.minDepth < 0.0f) bad = std::string("mobs.") + key + ": " + m.creature + ": min_distance and min_depth must be >= 0";
                            else if (m.minDepth > 0.0f && list == &d.surfaceMobs) bad = std::string("mobs.surface: ") + m.creature + ": min_depth is for the cave list";
                            else if (m.weight < 0.0f) bad = std::string("mobs.") + key + ": " + m.creature + ": weight must be >= 0";
                            else if (m.countMin < 1 || m.countMax < m.countMin || m.countMax > 8)
                                bad = std::string("mobs.") + key + ": " + m.creature + ": count must be 1..8 (or [min, max])";
                            if (!bad.empty()) break;
                            list->push_back(std::move(m));
                        }
                    }
                }
            }
            if (!bad.empty())
            {
                if (error) *error = "biomes.json: " + d.name + ": " + bad;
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
            if (b.trees.empty())
            {
                if (!need(b.treeLog, b.treeLogId, "biome " + b.name)) return false;
                if (!need(b.treeLeaves, b.treeLeavesId, "biome " + b.name)) return false;
            }
            else
            {
                // Still resolve defaults if present so legacy fields stay valid.
                if (auto id = blocks.find(b.treeLog)) b.treeLogId = *id;
                if (auto id = blocks.find(b.treeLeaves)) b.treeLeavesId = *id;
                for (auto& tv : b.trees)
                {
                    if (!need(tv.log, tv.logId, "biome " + b.name + " tree")) return false;
                    if (!need(tv.leaves, tv.leavesId, "biome " + b.name + " tree")) return false;
                }
            }
        }
    }
    if (!lootChestBlock.empty() && !need(lootChestBlock, lootChestId, "features.json loot_chest_block")) return false;
    if (auto& r = params.roads; r.enabled)
    {
        if (!need(r.block, r.blockId, "world.json roads.block") || !need(r.deck, r.deckId, "world.json roads.deck") ||
            !need(r.rail, r.railId, "world.json roads.rail") || !need(r.pier, r.pierId, "world.json roads.pier"))
            return false;
        r.blockByBiome.assign(biomes.size(), r.blockId);
        for (const auto& [biome, block] : r.biomeBlocks)
        {
            size_t i = 0;
            while (i < biomes.size() && biomes[i].name != biome) ++i;
            if (i == biomes.size())
            {
                if (error) *error = "world.json roads.biome_blocks: unknown biome '" + biome + "'";
                return false;
            }
            if (!need(block, r.blockByBiome[i], "world.json roads.biome_blocks." + biome)) return false;
        }
    }
    if (biomes.size() > 32)
    {
        if (error) *error = "biomes.json: at most 32 biomes";
        return false;
    }
    auto biomeIndex = [&](const std::string& name) -> int
    {
        for (size_t i = 0; i < biomes.size(); ++i)
            if (biomes[i].name == name) return static_cast<int>(i);
        return -1;
    };
    // Per-biome feature multipliers.
    for (auto& b : biomes)
    {
        b.featureMul.assign(features.size(), 1.0f);
        for (size_t i = 0; i < features.size(); ++i)
            b.featureMul[i] = features[i].placement == FeaturePlacement::Ground ? b.foliageDensity : b.resourceDensity;
        for (const auto& [name, mul] : b.featureDensity)
        {
            auto it = std::find_if(features.begin(), features.end(), [&](const FeatureDef& f)
            {
                return f.name == name;
            });
            if (it == features.end())
            {
                if (error) *error = "biome " + b.name + ": feature_density names unknown feature '" + name + "'";
                return false;
            }
            b.featureMul[static_cast<size_t>(it - features.begin())] = mul;
        }
        for (const auto& n : b.neighbors)
            if (biomeIndex(n) < 0)
            {
                if (error) *error = "biome " + b.name + ": neighbors names unknown biome '" + n + "'";
                return false;
            }
    }
    // Buffers between biomes that may not touch: the biome that may touch both whose climate point
    // is nearest the pair's midpoint.
    biomeBuffers.clear();
    for (size_t a = 0; a < biomes.size(); ++a)
        for (size_t b = a + 1; b < biomes.size(); ++b)
        {
            if (biomesMayTouch(a, b)) continue;
            const float mt = (biomes[a].temperature + biomes[b].temperature) * 0.5f, mm = (biomes[a].moisture + biomes[b].moisture) * 0.5f;
            int best = -1;
            float bestD = 1e30f;
            for (size_t c = 0; c < biomes.size(); ++c)
            {
                if (c == a || c == b || !biomesMayTouch(c, a) || !biomesMayTouch(c, b)) continue;
                const float dt = biomes[c].temperature - mt, dm = biomes[c].moisture - mm;
                if (dt * dt + dm * dm < bestD)
                {
                    bestD = dt * dt + dm * dm;
                    best = static_cast<int>(c);
                }
            }
            if (best < 0)
            {
                if (error) *error = "biomes.json: " + biomes[a].name + " and " + biomes[b].name + " may not touch, and no biome may touch both to sit between them";
                return false;
            }
            const float dt = biomes[a].temperature - biomes[b].temperature, dm = biomes[a].moisture - biomes[b].moisture;
            biomeBuffers.push_back({static_cast<u8>(a), static_cast<u8>(b), static_cast<u8>(best), std::sqrt(dt * dt + dm * dm) * params.biomeBuffer});
        }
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

bool WorldGenData::biomesMayTouch(size_t a, size_t b) const
{
    if (a == b) return true;
    auto allows = [&](const BiomeDef& from, const BiomeDef& to)
    {
        return from.neighbors.empty() || std::find(from.neighbors.begin(), from.neighbors.end(), to.name) != from.neighbors.end();
    };
    return allows(biomes[a], biomes[b]) && allows(biomes[b], biomes[a]);
}

} // namespace bq
