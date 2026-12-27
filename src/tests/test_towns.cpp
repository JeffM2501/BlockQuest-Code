// Towns and cities (docs/TOWNS.md, ADR-0030): town types and parts load and are checked, the Lua
// layout sandbox is closed and deterministic, layouts are the same however the world is queried,
// parts never overlap and keep ordinary POIs out, every required district is built, the parts'
// voxels reach generated chunks on levelled ground, a mountain hold can be walked through, and its
// gate sits in a hill (ctx.mound) with a clear way in, and a walled town's rampart walk goes all the
// way round with no step over 2 blocks.
#include <doctest.h>

#include "TestWorld.h"

#include "bq/game/GameContent.h"
#include "bq/nav/NavGrid.h"
#include "bq/vfs/AssetSystem.h"
#include "bq/worldgen/TownPlanner.h"
#include "bq/worldgen/WorldGenerator.h"
#include "bq/worldgen/WorldPreview.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>

using namespace bq;

namespace
{

const GameContent& content()
{
    static std::optional<GameContent> c;
    static vfs::AssetSystem assets;
    if (!c)
    {
        REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
        std::string err;
        c = loadGameContent(assets.vfs, &err);
        REQUIRE_MESSAGE(c, err);
    }
    return *c;
}

// The real content with one town type, founded in every biome and every region its relief allows
// (as the client's --only-town does). `script` replaces the type's script when given.
struct OneTownWorld
{
    WorldGenData data;
    std::unique_ptr<WorldGenerator> gen;

    OneTownWorld(const std::string& id, u64 seed, const std::string& script = {}) : data(content().worldgen)
    {
        if (!script.empty())
        {
            data.towns.addScript("test_script", script);
            TownDef d;
            d.id = id;
            d.script = "test_script";
            d.radius = 48;
            d.minParts = 1;
            d.maxRelief = 1000.0f;
            std::string err;
            REQUIRE_MESSAGE(data.towns.upsert(d, &err), err);
        }
        REQUIRE(data.towns.find(id));
        data.towns.keepOnly(id, true);
        data.params.towns.enabled = true;
        data.params.towns.density = 1.0f;
        for (auto& b : data.biomes) b.townDensity = 1.0f;
        gen = std::make_unique<WorldGenerator>(seed, data, content().blockRegistry, content().stamps);
    }
    const TownPlanner& towns() const { return gen->placer().towns(); }
    const TownDef& def() const { return data.towns.towns().front(); }
    std::shared_ptr<const TownPlan> at(i32 x, i32 z, u64 seed = 1) const { return towns().planAt(def(), x, z, seed); }
    // Up to `n` laid-out towns from the regions nearest the origin (failed layouts included).
    std::vector<std::shared_ptr<const TownPlan>> nearest(size_t n, i32 rings = 3) const
    {
        std::vector<std::shared_ptr<const TownPlan>> out;
        for (i32 r = 0; r <= rings && out.size() < n; ++r)
            for (i32 rz = -r; rz <= r && out.size() < n; ++rz)
                for (i32 rx = -r; rx <= r && out.size() < n; ++rx)
                    if (std::max(std::abs(rx), std::abs(rz)) == r)
                        if (auto p = towns().planInRegion(rx, rz)) out.push_back(p);
        return out;
    }
};

// Chunks straight from a generator, cached by column (voxel lookups and navigation).
struct GenSource : nav::NavSource
{
    const ColumnSource& gen;
    mutable std::map<std::pair<i32, i32>, std::vector<Chunk>> cache;
    explicit GenSource(const ColumnSource& g) : gen(g) {}
    const std::vector<Chunk>& col(ColumnCoord c) const
    {
        auto key = std::make_pair(c.x, c.z);
        auto it = cache.find(key);
        if (it == cache.end()) it = cache.emplace(key, gen.generateColumn(c)).first;
        return it->second;
    }
    bool columnReady(ColumnCoord) const override { return true; }
    u32 columnVersion(ColumnCoord) const override { return 0; }
    const std::vector<Chunk>* columnChunks(ColumnCoord c) const override { return &col(c); }
    Voxel voxelAt(i32 x, i32 y, i32 z) const override
    {
        if (y < kWorldMinY || y >= kWorldMaxY) return Voxel::air();
        const auto& chunks = col({floorDiv(x, kChunkSize), floorDiv(z, kChunkSize)});
        const i32 ry = y - kWorldMinY;
        return chunks[static_cast<size_t>(ry / kChunkSize)].get(floorMod(x, kChunkSize), ry % kChunkSize, floorMod(z, kChunkSize));
    }
};

bool isPlaza(const PlacedStamp& p) { return p.stamp->meta.town && p.stamp->meta.town->district == "plaza"; }

bool hasLine(const TownPlan& plan, const std::string& text)
{
    return std::any_of(plan.log.begin(), plan.log.end(), [&](const std::string& l)
    { return l.find(text) != std::string::npos; });
}

} // namespace

TEST_CASE("towns: the shipped town types, themes, scripts and parts load")
{
    const auto& c = content();
    const auto& towns = c.worldgen.towns;
    REQUIRE(towns.towns().size() >= 5);
    for (const char* id : {"walled_town", "city", "desert_town", "snow_village", "mountain_hold"}) CHECK_MESSAGE(towns.find(id), id);
    // Several biomes have towns of their own, and one town is dug into the rock.
    std::set<std::string> biomes;
    for (const auto& t : towns.towns()) biomes.insert(t.biomes.begin(), t.biomes.end());
    CHECK(biomes.size() >= 5);
    bool underground = false;
    std::map<std::string, int> parts;
    for (const auto& s : c.stamps.stamps())
    {
        if (!s.meta.isTownPart()) continue;
        REQUIRE_MESSAGE(s.meta.town, s.meta.id);
        CHECK_MESSAGE(!s.meta.town->district.empty(), s.meta.id);
        ++parts[s.meta.town->district];
        underground = underground || s.meta.town->underground;
    }
    CHECK(underground);
    // Every district a town type requires has parts.
    for (const auto& t : towns.towns())
        for (const auto& d : t.districts) CHECK_MESSAGE(parts[d] > 0, t.id << " requires " << d);
    for (const auto& t : towns.towns())
        for (const auto& [biome, theme] : t.themes) CHECK_MESSAGE(towns.theme(theme), t.id << ": " << theme);
    // Every biome a town type is founded in exists (a misspelt one would just never match).
    for (const auto& t : towns.towns())
        for (const auto& b : t.biomes)
            CHECK_MESSAGE(std::any_of(content().worldgen.biomes.begin(), content().worldgen.biomes.end(), [&](const auto& def)
            { return def.name == b; }),
                t.id << ": unknown biome " << b);
}

TEST_CASE("towns: market stalls sell, craft halls have trainers and stations, NPC anchors resolve")
{
    const auto& c = content();
    for (const auto& s : c.stamps.stamps())
    {
        if (!s.meta.isTownPart()) continue;
        CAPTURE(s.meta.id);
        int vendors = 0, stations = 0, npcs = 0;
        for (const auto& m : s.meta.markers)
        {
            if (m.type == StampMarkerType::CraftingStation) ++stations;
            if (m.type != StampMarkerType::NpcAnchor) continue;
            ++npcs;
            const VendorDef* v = c.items.vendor(m.tag);
            const CreatureDef* cr = c.combat.creature(m.tag);
            CHECK_MESSAGE((v || (cr && (cr->npc || cr->dummy))), m.tag); // Stage 17: or a practice dummy
            if (v)
            {
                ++vendors;
                const CreatureDef* who = c.combat.creature(v->creature);
                CHECK((who && who->npc));
            }
        }
        const std::string& d = s.meta.town->district;
        // A stall sells, except the quest-givers' stalls (Stage 11's biome chains), which hold npcs.
        const auto& tags = s.meta.town->tags;
        const bool givers = std::find(tags.begin(), tags.end(), "quest_givers") != tags.end();
        if (s.meta.id.starts_with("stall_")) CHECK((givers ? npcs >= 1 && vendors == 0 : vendors >= 1));
        if (d == "crafting") CHECK((stations >= 1 && vendors >= 1));
        if (d == "temple" || d == "guild" || d == "guard") CHECK(npcs >= 1);
    }
}

TEST_CASE("towns: bad town types, themes and scripts are rejected")
{
    std::vector<std::string> errors;
    TownDatabase db;
    for (const char* bad : {R"({})", R"({"id":"a"})", R"({"id":"a","script":"s","radius":5})", R"({"id":"a","script":"s","relief":[10,2]})",
             R"({"id":"a","script":"s","themes":[]})", R"({"id":"a","script":"s","params":3})", R"({"id":"a","script":"s","min_parts":0})", R"([1])"})
    {
        errors.clear();
        db.parseTown(bad, "bad.json", errors);
        CHECK_MESSAGE(!errors.empty(), bad);
    }
    errors.clear();
    db.parseTown(R"({"id":"a","script":"s"})", "a.json", errors);
    CHECK(errors.empty());
    db.parseTown(R"({"id":"a","script":"s"})", "a2.json", errors);
    CHECK(errors.size() == 1); // duplicate id

    const auto& c = content();
    std::string err;
    {
        TownDatabase t; // the script is missing
        t.parseTown(R"({"id":"a","script":"nope"})", "a.json", errors);
        CHECK_FALSE(t.resolve(c.stamps, c.blockRegistry, &err));
        CHECK(err.find("nope") != std::string::npos);
    }
    {
        TownDatabase t; // the script doesn't compile
        errors.clear();
        t.parseTown(R"({"id":"a","script":"s"})", "a.json", errors);
        t.addScript("s", "return { layout = function(ctx) if then end }");
        CHECK_FALSE(t.resolve(c.stamps, c.blockRegistry, &err));
    }
    {
        TownDatabase t; // a theme swaps to a block that doesn't exist
        errors.clear();
        t.parseThemes(R"({"themes":[{"id":"x","swap":{"cobblestone":"no_such_block"}}]})", "themes.json", errors);
        CHECK(errors.empty());
        CHECK_FALSE(t.resolve(c.stamps, c.blockRegistry, &err));
    }
    {
        TownDatabase t; // a town names a theme that doesn't exist
        errors.clear();
        t.parseTown(R"({"id":"a","script":"s","themes":{"*":"missing"}})", "a.json", errors);
        t.addScript("s", "return { layout = function(ctx) end }");
        CHECK_FALSE(t.resolve(c.stamps, c.blockRegistry, &err));
    }
    // A town_part stamp needs its town block with a district.
    CHECK_FALSE(parseStampMeta(R"({"id":"p","type":"town_part","size":[3,3,3],"anchor":[1,1,1]})").meta.has_value());
    CHECK_FALSE(parseStampMeta(R"({"id":"p","type":"town_part","size":[3,3,3],"anchor":[1,1,1],"town":{}})").meta.has_value());
    CHECK(parseStampMeta(R"({"id":"p","type":"town_part","size":[3,3,3],"anchor":[1,1,1],"town":{"district":"house"}})").meta.has_value());
}

TEST_CASE("towns: the layout sandbox has no escape hatches, stable table order and hard limits")
{
    const std::string probe = R"(return { layout = function(ctx)
  local open = {}
  for _, n in ipairs({ "io", "os", "load", "dofile", "loadfile", "collectgarbage" }) do
    if _ENV[n] ~= nil then open[#open + 1] = n end
  end
  if math.random ~= nil or math.randomseed ~= nil then open[#open + 1] = "math.random" end
  ctx.log("open: " .. table.concat(open, ","))
  local t = {}
  for i = 1, 40 do t["key" .. i] = i end
  local order = {}
  for k in pairs(t) do order[#order + 1] = k end
  ctx.log("order: " .. table.concat(order, ","))
  ctx.log(string.format("rng: %.6f %d", ctx.rng.float(), ctx.rng.int(1, 1000)))
  ctx.place({ part = "house_small", x = ctx.x, z = ctx.z })
end })";
    OneTownWorld a("probe", 5, probe), b("probe", 99, probe);
    const auto pa = a.at(300, 300, 42), pb = b.at(300, 300, 42);
    REQUIRE(pa);
    REQUIRE(pb);
    REQUIRE_MESSAGE(pa->ok(), pa->error);
    CHECK(hasLine(*pa, "open: "));
    for (const auto& l : pa->log)
        if (l.starts_with("open: ")) CHECK_MESSAGE(l == "open: ", l);
    // Fresh Lua states (other world seeds) iterate the same table in the same order, and the
    // town's seeded random numbers repeat.
    CHECK(pa->log == pb->log);

    auto fails = [&](const std::string& body, const char* why)
    {
        OneTownWorld w("bad", 5, "return { layout = function(ctx) " + body + " end }");
        const auto p = w.at(300, 300);
        REQUIRE(p);
        CHECK_MESSAGE(!p->ok(), why);
        CHECK_MESSAGE(!p->error.empty(), why);
        CHECK(p->parts.empty());
    };
    fails("while true do end", "endless loop");
    fails("local t = {} for i = 1, 1e9 do t[i] = string.rep('x', 4096) .. i end", "memory bomb");
    fails("error('boom')", "script error");
    fails("", "fewer parts than min_parts");
    fails("ctx.place({ part = 'no_such_part', x = ctx.x, z = ctx.z })", "unknown part");
}

TEST_CASE("towns: layouts are deterministic and independent of query order")
{
    const auto& c = content();
    const WorldGenerator a(4242, c.worldgen, c.blockRegistry, c.stamps), b(4242, c.worldgen, c.blockRegistry, c.stamps);
    // b sees the world in small tiles, far corner first, before the whole area.
    for (i32 z = 1; z >= -2; --z)
        for (i32 x = 1; x >= -2; --x) (void)b.placer().placementsTouching(x * 1024, z * 1024, x * 1024 + 1023, z * 1024 + 1023);
    const auto pa = placementsAround(a, 0, 0, 2048), pb = placementsAround(b, 0, 0, 2048);
    size_t townParts = 0;
    for (const auto& p : pa) townParts += p.stamp->meta.isTownPart() ? 1 : 0;
    CHECK(townParts > 100);
    CHECK(placementDigest(pa) == placementDigest(pb));
    // Town part POI keys are unique (vendors and spawners key on them).
    std::set<u64> keys;
    for (const auto& p : pa)
        if (p.stamp->meta.isTownPart()) CHECK(keys.insert(p.poiKey()).second);
}

TEST_CASE("towns: min_distance is validated, enforced between centres, and independent of query order")
{
    CHECK_FALSE(parseGenParams(R"({"towns":{"min_distance":-1}})").has_value());
    CHECK_FALSE(parseGenParams(R"({"towns":{"min_distance":5000}})").has_value());
    auto parsed = parseGenParams(R"({"towns":{"min_distance":600}})");
    REQUIRE(parsed.has_value());
    CHECK(parsed->towns.minDistance == doctest::Approx(600.0f));

    const auto& c = content();
    REQUIRE(c.worldgen.params.towns.minDistance >= 600.0f);

    // Shipped world: every pair of town sites keeps at least min_distance between centres.
    {
        const WorldGenerator g(4242, c.worldgen, c.blockRegistry, c.stamps);
        const auto& towns = g.placer().towns();
        std::vector<TownSite> sites;
        for (i32 rz = -5; rz <= 5; ++rz)
            for (i32 rx = -5; rx <= 5; ++rx)
                if (auto s = towns.siteInRegion(rx, rz)) sites.push_back(*s);
        REQUIRE(sites.size() >= 20);
        const double minDist = static_cast<double>(c.worldgen.params.towns.minDistance);
        for (size_t i = 0; i < sites.size(); ++i)
            for (size_t j = i + 1; j < sites.size(); ++j)
            {
                const double d = std::hypot(static_cast<double>(sites[i].centerX - sites[j].centerX),
                    static_cast<double>(sites[i].centerZ - sites[j].centerZ));
                CHECK_MESSAGE(d >= minDist,
                    "(" << sites[i].centerX << "," << sites[i].centerZ << ") and (" << sites[j].centerX << "," << sites[j].centerZ << ") d=" << d);
            }
    }

    // Large min_distance spanning beyond one region: still places towns, enforces spacing, and
    // yields identical sites regardless of region query order.
    {
        WorldGenData data = c.worldgen;
        data.params.towns.enabled = true;
        data.params.towns.density = 1.0f;
        data.params.towns.minDistance = 1200.0f;
        for (auto& b : data.biomes) b.townDensity = 1.0f;

        const WorldGenerator a(9001, data, c.blockRegistry, c.stamps), b(9001, data, c.blockRegistry, c.stamps);
        const auto& ta = a.placer().towns();
        const auto& tb = b.placer().towns();

        // Query b in reverse order first so its cache fills from the opposite corner.
        for (i32 rz = 5; rz >= -5; --rz)
            for (i32 rx = 5; rx >= -5; --rx) (void)tb.siteInRegion(rx, rz);

        std::vector<TownSite> sites;
        for (i32 rz = -4; rz <= 4; ++rz)
            for (i32 rx = -4; rx <= 4; ++rx)
            {
                const auto sa = ta.siteInRegion(rx, rz), sb = tb.siteInRegion(rx, rz);
                REQUIRE(sa.has_value() == sb.has_value());
                if (sa)
                {
                    CHECK(sa->centerX == sb->centerX);
                    CHECK(sa->centerZ == sb->centerZ);
                    CHECK(sa->def == sb->def);
                    sites.push_back(*sa);
                }
            }
        REQUIRE(sites.size() >= 8);
        for (size_t i = 0; i < sites.size(); ++i)
            for (size_t j = i + 1; j < sites.size(); ++j)
            {
                const double d = std::hypot(static_cast<double>(sites[i].centerX - sites[j].centerX),
                    static_cast<double>(sites[i].centerZ - sites[j].centerZ));
                CHECK(d >= 1200.0);
            }
    }
}

TEST_CASE("towns: parts never overlap, stay inside their square, and keep ordinary POIs out")
{
    const auto& c = content();
    const WorldGenerator g(777, c.worldgen, c.blockRegistry, c.stamps);
    const auto plans = townsAround(g, 0, 0, 2048);
    REQUIRE(plans.size() >= 4);
    for (const auto& plan : plans)
    {
        CAPTURE(plan->site.def->id);
        CAPTURE(plan->site.centerX);
        CAPTURE(plan->site.centerZ);
        CHECK_MESSAGE(plan->ok(), plan->error);
        const auto& s = plan->site;
        for (size_t i = 0; i < plan->parts.size(); ++i)
        {
            const auto& p = plan->parts[i];
            CHECK(p.minX >= s.minX());
            CHECK(p.minZ >= s.minZ());
            CHECK(p.minX + p.sizeX - 1 <= s.maxX());
            CHECK(p.minZ + p.sizeZ - 1 <= s.maxZ());
            if (isPlaza(p)) continue;
            for (size_t j = i + 1; j < plan->parts.size(); ++j)
            {
                const auto& q = plan->parts[j];
                if (isPlaza(q)) continue;
                const bool apartXZ = p.minX + p.sizeX <= q.minX || q.minX + q.sizeX <= p.minX || p.minZ + p.sizeZ <= q.minZ || q.minZ + q.sizeZ <= p.minZ;
                const bool apartY = p.baseY() + p.stamp->meta.size.y <= q.baseY() || q.baseY() + q.stamp->meta.size.y <= p.baseY();
                CHECK_MESSAGE((apartXZ || apartY), p.stamp->meta.id << " overlaps " << q.stamp->meta.id);
            }
        }
    }
    for (const auto& p : placementsAround(g, 0, 0, 2048))
    {
        if (!p.stamp->meta.isStandalonePoi()) continue;
        for (const auto& plan : plans)
        {
            const auto& s = plan->site;
            const bool outside = p.minX + p.sizeX <= s.minX() || p.minX > s.maxX() || p.minZ + p.sizeZ <= s.minZ() || p.minZ > s.maxZ();
            CHECK_MESSAGE(outside, p.stamp->meta.id << " inside " << s.def->id);
        }
    }
}

TEST_CASE("towns: every town type builds all its required districts")
{
    for (const auto& def : content().worldgen.towns.towns())
    {
        CAPTURE(def.id);
        int ok = 0;
        for (u64 seed : {11ull, 12ull})
        {
            OneTownWorld w(def.id, seed);
            for (const auto& plan : w.nearest(2))
            {
                if (!plan->ok()) continue; // a site the script turned down (the hold's rock too thin)
                ++ok;
                CHECK(plan->parts.size() >= static_cast<size_t>(def.minParts));
                for (const auto& d : def.districts) CHECK_MESSAGE(plan->count(d) > 0, d << " missing at " << plan->site.centerX << ", " << plan->site.centerZ);
            }
        }
        CHECK(ok >= 2);
    }
}

TEST_CASE("towns: the biome chains' quest-givers find room in every town type that lists them (Stage 11)")
{
    // Each quest-giver npc (Stage 11 milestone 15) stands at an anchor in one part; a town type that lists the part
    // must actually place it, or its biome's chain has nobody to start it.
    const auto& c = content();
    std::map<std::string, std::vector<std::string>> giversIn; // part id -> the npc creatures anchored in it
    for (const auto& s : c.stamps.stamps())
        for (const auto& m : s.meta.markers)
            if (m.type == StampMarkerType::NpcAnchor && !c.items.vendor(m.tag) && c.combat.creature(m.tag) && (m.tag == "village_reeve" || m.tag == "desert_scout" || m.tag == "snow_trapper" || m.tag == "hold_thane"))
                giversIn[s.meta.id].push_back(m.tag);
    REQUIRE(giversIn.size() == 4); // stall_wardens, stall_scout, stall_trapper, hold_hall
    for (const auto& def : c.worldgen.towns.towns())
    {
        CAPTURE(def.id);
        int towns = 0;
        for (u64 seed : {11ull, 12ull, 13ull})
        {
            OneTownWorld w(def.id, seed);
            for (const auto& plan : w.nearest(2))
            {
                if (!plan->ok()) continue;
                std::set<std::string> placed;
                for (const auto& p : plan->parts)
                    if (p.stamp) placed.insert(p.stamp->meta.id);
                bool lists = false;
                for (const auto& [part, givers] : giversIn)
                {
                    const bool listed = def.paramsJson.find("\"" + part + "\"") != std::string::npos;
                    lists = lists || listed;
                    if (listed) CHECK_MESSAGE(placed.count(part), part << " not placed at " << plan->site.centerX << ", " << plan->site.centerZ);
                }
                towns += lists ? 1 : 0;
            }
        }
        CHECK(towns >= 2); // every shipped town type has a giver
    }
}

TEST_CASE("towns: signposts stand by the roads into every town")
{
    // Walled towns put one by each main road near the edge; a mountain hold one by its gate road.
    // A steep edge can refuse one, so each type needs most of its signs over a few towns.
    for (const auto& def : content().worldgen.towns.towns())
    {
        CAPTURE(def.id);
        int towns = 0, signs = 0;
        for (u64 seed : {11ull, 12ull, 13ull})
        {
            OneTownWorld w(def.id, seed);
            for (const auto& plan : w.nearest(2))
            {
                if (!plan->ok()) continue;
                ++towns;
                for (const auto& part : plan->parts)
                {
                    if (part.stamp->meta.id != "town_sign") continue;
                    ++signs;
                    // Beside a road: some road passes within a few metres of the board.
                    const float cx = static_cast<float>(part.minX) + static_cast<float>(part.sizeX) * 0.5f;
                    const float cz = static_cast<float>(part.minZ) + static_cast<float>(part.sizeZ) * 0.5f;
                    bool byRoad = false;
                    for (const auto& r : plan->roads)
                        for (float t = 0.0f; t <= 1.0f && !byRoad; t += 0.02f)
                        {
                            const float rx = static_cast<float>(r.x1) + (static_cast<float>(r.x2 - r.x1)) * t;
                            const float rz = static_cast<float>(r.z1) + (static_cast<float>(r.z2 - r.z1)) * t;
                            byRoad = std::hypot(rx - cx, rz - cz) < r.halfWidth + 5.0f;
                        }
                    CHECK_MESSAGE(byRoad, "a sign at " << cx << ", " << cz << " is nowhere near a road");
                    // Fully above ground: no mound/terrain/water buries the sign or blocks its faces.
                    for (i32 z = part.minZ; z < part.minZ + part.sizeZ; ++z)
                        for (i32 x = part.minX; x < part.minX + part.sizeX; ++x)
                        {
                            CHECK_MESSAGE(!w.gen->wetAt(x, z), "sign underwater at " << x << ", " << z);
                            CHECK_MESSAGE(w.gen->surfaceHeight(x, z) <= static_cast<float>(part.groundY) + 0.01f,
                                "sign footprint ground " << w.gen->surfaceHeight(x, z) << " > groundY " << part.groundY << " at " << x << ", " << z);
                        }
                    for (i32 z = part.minZ - 1; z <= part.minZ + part.sizeZ; ++z)
                        for (i32 x = part.minX - 1; x <= part.minX + part.sizeX; ++x)
                        {
                            if (x >= part.minX && x < part.minX + part.sizeX && z >= part.minZ && z < part.minZ + part.sizeZ) continue;
                            const float sh = w.gen->surfaceHeight(x, z);
                            CHECK_MESSAGE(sh <= static_cast<float>(part.groundY) + 0.5f,
                                "sign neighbour ground " << sh << " > groundY " << part.groundY << " at " << x << ", " << z << " (sign " << part.minX << "," << part.minZ << ")");
                        }
                }
            }
        }
        REQUIRE(towns > 0);
        const int perTown = def.script == "mountain_hold" ? 1 : 4;
        CHECK(signs * 4 >= towns * perTown * 3); // three in four, at least
    }
}

TEST_CASE("towns: a mailbox stands near where visitors arrive in every town (Stage 12 milestone 4)")
{
    for (const auto& def : content().worldgen.towns.towns())
    {
        CAPTURE(def.id);
        int towns = 0, boxes = 0;
        for (u64 seed : {11ull, 12ull, 13ull})
        {
            OneTownWorld w(def.id, seed);
            for (const auto& plan : w.nearest(2))
            {
                if (!plan->ok()) continue;
                ++towns;
                int here = 0;
                for (const auto& part : plan->parts)
                {
                    if (part.stamp->meta.id != "mailbox") continue;
                    ++here;
                    const float d = std::hypot(static_cast<float>(part.minX - plan->spawnX), static_cast<float>(part.minZ - plan->spawnZ));
                    CHECK_MESSAGE(d < 24.0f, "the mailbox is " << d << " m from the arrival spot");
                }
                CHECK(here <= 1);
                boxes += here;
            }
        }
        REQUIRE(towns > 0);
        CHECK(boxes == towns);
    }
}

TEST_CASE("towns: part voxels reach generated chunks on levelled ground")
{
    OneTownWorld w("walled_town", 31);
    std::shared_ptr<const TownPlan> plan;
    for (const auto& p : w.nearest(4))
        if (!plan && p->ok()) plan = p;
    REQUIRE(plan);
    GenSource src(*w.gen);
    int checked = 0;
    for (const auto& p : plan->parts)
    {
        if (isPlaza(p) || !p.level || checked >= 8) continue;
        ++checked;
        CAPTURE(p.stamp->meta.id);
        // Inside the footprint the ground is exactly the part's ground height.
        for (i32 z = p.minZ; z < p.minZ + p.sizeZ; z += 2)
            for (i32 x = p.minX; x < p.minX + p.sizeX; x += 2) CHECK(w.gen->surfaceHeight(x, z) == doctest::Approx(static_cast<float>(p.groundY)));
        for (i32 z = p.minZ; z < p.minZ + p.sizeZ; z += 3)
            for (i32 x = p.minX; x < p.minX + p.sizeX; x += 3)
                for (i32 ly = 0; ly < p.stamp->meta.size.y; ++ly)
                {
                    const Voxel expected = p.voxelAt(x, p.baseY() + ly, z);
                    if (expected != kStampKeepVoxel) CHECK(src.voxelAt(x, p.baseY() + ly, z) == expected);
                }
    }
    CHECK(checked == 8);
}

TEST_CASE("towns: a mountain hold's halls are reachable on foot from outside its gate")
{
    int holds = 0;
    for (u64 seed : {21ull, 22ull, 23ull})
    {
        OneTownWorld w("mountain_hold", seed);
        for (const auto& plan : w.nearest(1))
        {
            if (!plan->ok()) continue;
            ++holds;
            CAPTURE(seed);
            CAPTURE(plan->site.centerX);
            CAPTURE(plan->site.centerZ);
            GenSource src(*w.gen);
            nav::NavGrid grid(src, content().blockRegistry);
            nav::PathQuery q;
            q.maxNodes = 80000;
            q.maxRadius = 300.0f;
            const glm::vec3 from(static_cast<float>(plan->spawnX) + 0.5f, w.gen->surfaceHeight(plan->spawnX, plan->spawnZ) + 1.0f,
                static_cast<float>(plan->spawnZ) + 0.5f);
            int rooms = 0;
            for (const auto& p : plan->parts)
            {
                if (p.level || p.stamp->meta.town->district == "connector") continue;
                CAPTURE(p.stamp->meta.id);
                ++rooms;
                // A standable floor at the hold's walking level near the room's centre.
                std::optional<glm::vec3> goal;
                for (int ring = 0; ring < 5 && !goal; ++ring)
                    for (int dz = -ring; dz <= ring && !goal; ++dz)
                        for (int dx = -ring; dx <= ring && !goal; ++dx)
                        {
                            const i32 x = p.minX + p.sizeX / 2 + dx, z = p.minZ + p.sizeZ / 2 + dz;
                            for (float f : grid.floors(x, z))
                                if (f >= static_cast<float>(p.groundY) - 0.5f && f <= static_cast<float>(p.groundY) + 2.0f)
                                {
                                    goal = glm::vec3(static_cast<float>(x) + 0.5f, f, static_cast<float>(z) + 0.5f);
                                    break;
                                }
                        }
                REQUIRE(goal);
                CHECK(grid.findPath(from, *goal, q).found);
            }
            CHECK(rooms >= 5);
            // The gate is buried in a hill: the ground over it is above its roof, while the
            // ground just in front of its door is still at its floor.
            REQUIRE_FALSE(plan->mounds.empty());
            for (const auto& p : plan->parts)
            {
                if (p.stamp->meta.id != "hold_gate") continue;
                const i32 top = p.baseY() + p.stamp->meta.size.y;
                const i32 cx = p.minX + p.sizeX / 2, cz = p.minZ + p.sizeZ / 2;
                CHECK(w.gen->landHeight(cx, cz) >= static_cast<float>(top));
                CHECK(w.gen->landHeight(p.minX, p.minZ) >= static_cast<float>(top));
            }
        }
    }
    CHECK(holds >= 1);
}

TEST_CASE("towns: a mound raises the land over it, slopes away, and leaves its open side cut")
{
    TownMound m;
    m.x1 = 0;
    m.z1 = 0;
    m.x2 = 9;
    m.z2 = 5;
    m.top = 50.0f;
    m.open = 0; // north (-z)
    const std::vector<TownMound> ms{m};
    CHECK(applyMounds(30.0f, ms, 4, 2) == doctest::Approx(50.0f));   // over it: the top
    CHECK(applyMounds(60.0f, ms, 4, 2) == doctest::Approx(60.0f));   // never lowers the land
    const float beside = applyMounds(30.0f, ms, 16, 2), farther = applyMounds(30.0f, ms, 24, 2);
    CHECK(beside < 50.0f);
    CHECK(beside > farther); // slopes away
    CHECK(applyMounds(30.0f, ms, 4, 12) > 30.0f);                    // behind it: hill
    CHECK(applyMounds(30.0f, ms, 4, -1) == doctest::Approx(30.0f));  // in front of the open side: cut
    CHECK(applyMounds(30.0f, ms, -1, -1) == doctest::Approx(30.0f)); // the cut is a metre wider
    CHECK(applyMounds(30.0f, ms, -8, -10) == doctest::Approx(30.0f)); // and flares out
    CHECK(applyMounds(30.0f, ms, 4, 2 + m.reach() + 6) == doctest::Approx(30.0f)); // past its reach: nothing
    // With a floor, the cut holds an approach: level at the door, then a ramp down to the land.
    m.floor = 40.0f;
    const std::vector<TownMound> withFloor{m};
    CHECK(applyMounds(30.0f, withFloor, 4, -1) == doctest::Approx(40.0f));
    const float ramp = applyMounds(30.0f, withFloor, 4, -10);
    CHECK(ramp < 40.0f);
    CHECK(ramp > 35.0f);
    CHECK(applyMounds(30.0f, withFloor, 4, -40) == doctest::Approx(30.0f));
    m.floor.reset();
    m.open = -1;
    CHECK(applyMounds(30.0f, std::vector<TownMound>{m}, 4, -1) > 40.0f); // closed: the hill comes round
}

TEST_CASE("towns: the test world has none, so worldgen golden values stay put")
{
    test::TestWorld w;
    const WorldGenerator g(1, w.data, w.blocks, w.stamps);
    CHECK_FALSE(g.placer().towns().enabled());
    CHECK(townsAround(g, 0, 0, 4096).empty());
}

TEST_CASE("towns: streets are graded smooth: no step over half a block per metre along any of them")
{
    for (const char* id : {"walled_town", "city", "desert_town", "snow_village", "mountain_hold"})
        for (u64 seed : {21ull, 22ull})
        {
            OneTownWorld w(id, seed);
            for (const auto& plan : w.nearest(1))
            {
                if (!plan->ok()) continue;
                CAPTURE(id);
                CAPTURE(seed);
                float worst = 0.0f;
                for (const auto& r : plan->roads)
                {
                    if (r.rect) continue;
                    REQUIRE(r.profile);
                    const float dx = static_cast<float>(r.x2 - r.x1), dz = static_cast<float>(r.z2 - r.z1);
                    const int n = std::max(1, static_cast<int>(std::ceil(std::sqrt(dx * dx + dz * dz))));
                    float prev = 0.0f;
                    for (int k = 0; k <= n; ++k)
                    {
                        const i32 x = r.x1 + static_cast<i32>(std::lround(dx * static_cast<float>(k) / static_cast<float>(n)));
                        const i32 z = r.z1 + static_cast<i32>(std::lround(dz * static_cast<float>(k) / static_cast<float>(n)));
                        const float h = w.gen->landHeight(x, z);
                        if (k > 0) worst = std::max(worst, std::abs(h - prev));
                        prev = h;
                    }
                }
                CHECK(worst <= 0.5f);
            }
        }
}

TEST_CASE("towns: a walled town's rampart walk goes all the way round, with no step over 2 blocks")
{
    // Cells a player can stand in on top of the ring (wall pieces, gatehouses, corner towers):
    // solid underfoot, room for head and body, at or above the walk's layer. Two such cells side
    // by side are joined when one is at most 2 above the other, so a walker climbs it without a
    // jump. Every place where two ring pieces touch must be crossed by such a join, and when the
    // ring has no breach the whole walk is one piece.
    const BlockRegistry& blocks = content().blockRegistry;
    int towns = 0, joins = 0, steps = 0;
    for (u64 seed : {31ull, 32ull, 33ull, 34ull})
    {
        OneTownWorld w("walled_town", seed);
        for (const auto& plan : w.nearest(2))
        {
            if (!plan->ok()) continue;
            CAPTURE(seed);
            CAPTURE(plan->site.centerX);
            CAPTURE(plan->site.centerZ);
            std::vector<const PlacedStamp*> ring;
            for (const auto& p : plan->parts)
                if (p.stamp->meta.town && p.stamp->meta.town->district == "wall") ring.push_back(&p);
            if (ring.size() < 8) continue;
            ++towns;
            GenSource src(*w.gen);
            auto solid = [&](i32 x, i32 y, i32 z)
            {
                const Voxel v = src.voxelAt(x, y, z);
                return !v.isEmpty() && blocks.solid(v.material());
            };
            std::map<std::tuple<i32, i32, i32>, size_t> cells; // standing cell -> its ring piece
            for (size_t i = 0; i < ring.size(); ++i)
            {
                const PlacedStamp& p = *ring[i];
                for (i32 z = p.minZ; z < p.minZ + p.sizeZ; ++z)
                    for (i32 x = p.minX; x < p.minX + p.sizeX; ++x)
                        for (i32 y = p.groundY + 6; y <= p.baseY() + p.stamp->meta.size.y + 1; ++y)
                            if (solid(x, y - 1, z) && !solid(x, y, z) && !solid(x, y + 1, z)) cells[{x, y, z}] = i;
            }
            // Union-find over the cells; pieces joined by a crossing are recorded.
            std::map<std::tuple<i32, i32, i32>, std::tuple<i32, i32, i32>> parent;
            std::function<std::tuple<i32, i32, i32>(std::tuple<i32, i32, i32>)> find = [&](std::tuple<i32, i32, i32> c)
            {
                auto it = parent.find(c);
                if (it == parent.end() || it->second == c) return c;
                return it->second = find(it->second);
            };
            std::set<std::pair<size_t, size_t>> crossed;
            for (const auto& [c, piece] : cells)
            {
                const auto [x, y, z] = c;
                for (const auto& [dx, dz] : {std::pair{1, 0}, std::pair{0, 1}})
                    for (i32 dy = -2; dy <= 2; ++dy)
                    {
                        auto n = cells.find({x + dx, y + dy, z + dz});
                        if (n == cells.end()) continue;
                        parent[find(c)] = find(n->first);
                        if (n->second != piece)
                        {
                            crossed.insert(std::minmax(piece, n->second));
                            if (dy != 0) ++steps;
                        }
                    }
            }
            // Every two ring pieces that touch side by side are crossed on the walk.
            auto touch = [](const PlacedStamp& a, const PlacedStamp& b)
            {
                const bool xTouch = a.minX + a.sizeX == b.minX || b.minX + b.sizeX == a.minX;
                const bool zTouch = a.minZ + a.sizeZ == b.minZ || b.minZ + b.sizeZ == a.minZ;
                const bool xOverlap = a.minX < b.minX + b.sizeX && b.minX < a.minX + a.sizeX;
                const bool zOverlap = a.minZ < b.minZ + b.sizeZ && b.minZ < a.minZ + a.sizeZ;
                return (xTouch && zOverlap) || (zTouch && xOverlap);
            };
            std::vector<size_t> group(ring.size());
            for (size_t i = 0; i < ring.size(); ++i) group[i] = i;
            std::function<size_t(size_t)> root = [&](size_t i)
            { return group[i] == i ? i : group[i] = root(group[i]); };
            for (size_t i = 0; i < ring.size(); ++i)
                for (size_t j = i + 1; j < ring.size(); ++j)
                    if (touch(*ring[i], *ring[j]))
                    {
                        group[root(i)] = root(j);
                        ++joins;
                        CHECK_MESSAGE(crossed.contains({i, j}), ring[i]->stamp->meta.id << " at " << ring[i]->minX << "," << ring[i]->minZ << " (y " << ring[i]->groundY << ") to " << ring[j]->stamp->meta.id << " at " << ring[j]->minX << "," << ring[j]->minZ << " (y " << ring[j]->groundY << ")");
                    }
            // No breach: one walk from every piece to every other.
            bool whole = true;
            for (size_t i = 1; i < ring.size(); ++i) whole = whole && root(i) == root(0);
            if (whole)
            {
                std::map<std::tuple<i32, i32, i32>, size_t> sizes;
                for (const auto& [c, piece] : cells) ++sizes[find(c)];
                const auto biggest = std::max_element(sizes.begin(), sizes.end(), [](const auto& a, const auto& b)
                { return a.second < b.second; })
                                         ->first;
                std::set<size_t> reached;
                for (const auto& [c, piece] : cells)
                    if (find(c) == biggest) reached.insert(piece);
                CHECK(reached.size() == ring.size());
            }
        }
    }
    MESSAGE(towns << " walled towns, " << joins << " joins, " << steps << " step crossings");
    CHECK(towns >= 3);
}

TEST_CASE("towns: ranches mix in with the farms, and each herd stays inside its fence")
{
    const auto& c = content();
    std::map<std::string, std::string> herd = {{"ranch_cows", "cow"}, {"ranch_sheep", "sheep"}, {"ranch_horses", "horse"}};
    for (const auto& [id, animal] : herd)
    {
        CAPTURE(id);
        const auto* s = c.stamps.find(id);
        REQUIRE(s);
        REQUIRE(s->meta.town);
        CHECK(s->meta.town->district == "farm");
        int animals = 0;
        for (const auto& m : s->meta.markers)
        {
            if (m.type != StampMarkerType::NpcAnchor) continue;
            const CreatureDef* cr = c.combat.creature(m.tag);
            REQUIRE(cr);
            CHECK(m.tag == animal);
            CHECK((cr->npc && cr->moveSpeed > 0.0 && cr->patrolRadius > 0.0 && !cr->model.empty()));
            // Where it may wander (its patrol circle, plus half its body) keeps half a metre off the
            // fence, which runs round the edge: the cells 0 and size - 1.
            const float reach = static_cast<float>(cr->patrolRadius) + std::max(cr->size.x, cr->size.z) * 0.5f + 0.5f;
            const float x = static_cast<float>(m.pos.x) + 0.5f, z = static_cast<float>(m.pos.z) + 0.5f;
            CHECK(x - reach >= 1.0f);
            CHECK(z - reach >= 1.0f);
            CHECK(x + reach <= static_cast<float>(s->meta.size.x - 1));
            CHECK(z + reach <= static_cast<float>(s->meta.size.z - 1));
            ++animals;
        }
        CHECK(animals >= 2);
        // The fence: every edge cell above the ground is solid but one, the way in: a gate that
        // E opens (and that closes by itself).
        int gates = 0;
        const glm::ivec3 sz = s->meta.size;
        for (i32 z = 0; z < sz.z; ++z)
            for (i32 x = 0; x < sz.x; ++x)
            {
                if (!(x == 0 || z == 0 || x == sz.x - 1 || z == sz.z - 1)) continue;
                const Voxel v = s->at(x, 1, z);
                REQUIRE_FALSE(v.isEmpty());
                CHECK(c.blockRegistry.solid(v.material()));
                if (const auto& t = c.blockRegistry.def(v.material()).toggle)
                {
                    ++gates;
                    CHECK(t->revertSeconds > 0.0f);
                    CHECK_FALSE(c.blockRegistry.solid(*c.blockRegistry.find(t->to)));
                }
            }
        CHECK(gates == 1);
    }

    // A walled town and a city lay some out among their fields.
    for (const char* type : {"walled_town", "city"})
    {
        CAPTURE(type);
        std::map<std::string, int> ranches;
        int farms = 0;
        for (u64 seed : {11ull, 12ull}) // two seeds: which kinds come up in one town is luck
        {
            OneTownWorld w(type, seed);
            for (const auto& plan : w.nearest(2))
                for (const auto& p : plan->parts)
                {
                    if (!p.stamp->meta.town || p.stamp->meta.town->district != "farm") continue;
                    ++farms;
                    if (herd.count(p.stamp->meta.id)) ++ranches[p.stamp->meta.id];
                }
        }
        CHECK(farms > 0);
        CHECK(ranches.size() >= 2);
    }
}

TEST_CASE("towns: walled towns have a company hall and cities two, each with a Hall Clerk and the vault (Stage 12 milestone 9)")
{
    const std::map<std::string, int> want{{"walled_town", 1}, {"city", 2}};
    const CookedStamp* hall = nullptr;
    for (const auto& def : content().worldgen.towns.towns())
    {
        CAPTURE(def.id);
        const int expected = want.contains(def.id) ? want.at(def.id) : 0;
        int towns = 0;
        for (u64 seed : {11ull, 12ull, 13ull})
        {
            OneTownWorld w(def.id, seed);
            for (const auto& plan : w.nearest(2))
            {
                if (!plan->ok()) continue;
                ++towns;
                int here = 0;
                for (const auto& part : plan->parts)
                    if (part.stamp->meta.id == "company_hall")
                    {
                        ++here;
                        hall = part.stamp;
                    }
                CHECK(here == expected);
            }
        }
        CHECK(towns > 0);
    }
    REQUIRE(hall);
    int clerks = 0;
    for (const auto& m : hall->meta.markers)
        if (m.type == StampMarkerType::NpcAnchor && m.tag == "hall_clerk") ++clerks;
    CHECK(clerks == 1);
    CHECK(content().blockRegistry.find("company_vault").has_value());
}

TEST_CASE("towns: every town has a pawnbroker and a Broker, and walled towns and cities an alchemist and a wholesaler (Stage 13 milestones 2, 3 and 6)")
{
    for (const auto& def : content().worldgen.towns.towns())
    {
        CAPTURE(def.id);
        const bool alchemist = def.id == "walled_town" || def.id == "city";
        int towns = 0;
        for (u64 seed : {11ull, 12ull, 13ull})
        {
            OneTownWorld w(def.id, seed);
            for (const auto& plan : w.nearest(2))
            {
                if (!plan->ok()) continue;
                ++towns;
                std::map<std::string, int> merchants;
                for (const auto& p : plan->parts)
                    if (p.stamp)
                        for (const auto& m : p.stamp->meta.markers)
                            if (m.type == StampMarkerType::NpcAnchor) ++merchants[m.tag];
                CAPTURE(plan->site.centerX);
                CAPTURE(plan->site.centerZ);
                CHECK(merchants["pawnbroker"] >= 1);
                CHECK(merchants["broker"] >= 1); // the Broker's office, or the hold's great hall (milestone 6)
                // Milestone 7: a Bazaar, with a Steward and 4 stalls in a walled town, 8 in a city.
                CHECK(merchants["bazaar_steward"] == (alchemist ? 1 : 0));
                CHECK(merchants["stall_merchant"] == (def.id == "city" ? 8 : def.id == "walled_town" ? 4 :
                                                                                                       0));
                CHECK(merchants["consigner"] == (alchemist ? 1 : 0)); // milestone 9: at the Steward's booth
                // Milestone 8: every stall has a counter to show its goods on, and a sign.
                for (const auto& p : plan->parts)
                    if (p.stamp && p.stamp->meta.id == "bazaar_stall")
                    {
                        int displays = 0, signs = 0;
                        for (const auto& m : p.stamp->meta.markers)
                        {
                            displays += m.type == StampMarkerType::Custom && m.tag == "stall_display";
                            signs += m.type == StampMarkerType::Custom && m.tag == "stall_sign";
                        }
                        CHECK(displays >= 1);
                        CHECK(signs == 1);
                    }
                if (alchemist) CHECK(merchants["alchemist"] >= 1);
                if (alchemist) CHECK(merchants["wholesaler"] >= 1); // the warehouse (milestone 3)
                CHECK(merchants["general_store"] >= 1);
            }
        }
        CHECK(towns >= 2);
    }
}
