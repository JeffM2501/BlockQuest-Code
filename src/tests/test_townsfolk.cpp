// Town names, the day and night clock, and townsfolk (docs/TOWNS.md): names come from the site's
// seed and the type's name style; the clock runs from game.json and travels as WorldTime; every
// town's walking graph joins its roads, farms and night spot; and on a real server pedestrians and
// farm workers appear when a player comes near, and farm workers leave their fields at night.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/DayClock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/net/SocialMessages.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"
#include "bq/worldgen/TownLife.h"
#include "bq/worldgen/TownPlanner.h"
#include "bq/worldgen/WorldGenerator.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <thread>

using namespace bq;

namespace
{

vfs::AssetSystem& assets()
{
    static vfs::AssetSystem a;
    static bool init = false;
    if (!init)
    {
        REQUIRE(vfs::initAssetSystem(a, CommandLine{}));
        init = true;
    }
    return a;
}

const GameContent& content()
{
    static std::optional<GameContent> c;
    if (!c)
    {
        std::string err;
        c = loadGameContent(assets().vfs, &err);
        REQUIRE_MESSAGE(c, err);
    }
    return *c;
}

// One town type founded wherever it can be (as --only-town does).
struct OneTown
{
    WorldGenData data;
    std::unique_ptr<WorldGenerator> gen;
    OneTown(const std::string& id, u64 seed) : data(content().worldgen)
    {
        data.towns.keepOnly(id, true);
        data.params.towns.enabled = true;
        data.params.towns.density = 1.0f;
        for (auto& b : data.biomes) b.townDensity = 1.0f;
        gen = std::make_unique<WorldGenerator>(seed, data, content().blockRegistry, content().stamps);
    }
    std::shared_ptr<const TownPlan> first() const
    {
        const auto& towns = gen->placer().towns();
        for (i32 r = 0; r <= 3; ++r)
            for (i32 rz = -r; rz <= r; ++rz)
                for (i32 rx = -r; rx <= r; ++rx)
                    if (std::max(std::abs(rx), std::abs(rz)) == r)
                        if (auto p = towns.planInRegion(rx, rz); p && p->ok()) return p;
        return nullptr;
    }
    TownLife life(const TownPlan& plan) const
    {
        return buildTownLife(plan, [this](i32 x, i32 z)
        { return gen->surfaceHeight(x, z); });
    }
};

} // namespace

TEST_CASE("town names: seeded, varied, styled, and checked when loaded")
{
    const auto& towns = content().worldgen.towns;
    CHECK(towns.nameStyleIds().size() >= 4);
    for (const auto& t : towns.towns())
    {
        CHECK_MESSAGE(towns.nameStyle(t.names), t.id << " has a name style");
        std::set<std::string> names;
        for (u64 s = 1; s <= 40; ++s)
        {
            const std::string n = towns.townName(t, s * 7919);
            CHECK(n == towns.townName(t, s * 7919)); // the same seed, the same name
            REQUIRE(!n.empty());
            CHECK_MESSAGE(n[0] >= 'A', n);
            CHECK_MESSAGE(n[0] <= 'Z', n);
            CHECK(n.find('{') == std::string::npos);
            names.insert(n);
        }
        CHECK_MESSAGE(names.size() >= 30, t.id << ": " << names.size() << " different names in 40");
    }
    // A type without a style keeps its own name.
    TownDef plain;
    plain.name = "Waystation";
    CHECK(towns.townName(plain, 5) == "Waystation");

    // Sites carry the name, and the same site is named the same on every run.
    OneTown a("walled_town", 1337), b("walled_town", 1337);
    const auto pa = a.first(), pb = b.first();
    REQUIRE(pa);
    REQUIRE(pb);
    CHECK(!pa->site.name.empty());
    CHECK(pa->site.name == pb->site.name);

    // Bad styles are refused when loading.
    std::vector<std::string> errors;
    TownDatabase db;
    for (const char* bad : {R"({})", R"({"styles":[{"forms":["{a}"],"lists":{"a":["x"]}}]})", R"({"styles":[{"id":"s","forms":["{b}"],"lists":{"a":["x"]}}]})",
             R"({"styles":[{"id":"s","forms":["{a}"],"lists":{"a":[]}}]})", R"({"styles":[{"id":"s","forms":[],"lists":{"a":["x"]}}]})"})
    {
        errors.clear();
        db.parseNames(bad, "names.json", errors);
        CHECK_MESSAGE(!errors.empty(), bad);
    }
    errors.clear();
    db.parseNames(R"({"styles":[{"id":"s","forms":["{a}{b} {c}"],"lists":{"a":["oak"],"b":["ford"],"c":["green"]}}]})", "names.json", errors);
    REQUIRE(errors.empty());
    TownDef d;
    d.names = "s";
    CHECK(db.townName(d, 1) == "Oakford Green");
    // A type naming a style names.json doesn't have.
    const auto& c = content();
    TownDatabase t;
    t.parseTown(R"({"id":"a","script":"s","names":"missing"})", "a.json", errors);
    t.addScript("s", "return { layout = function(ctx) end }");
    std::string err;
    CHECK_FALSE(t.resolve(c.stamps, c.blockRegistry, &err));
    CHECK(err.find("missing") != std::string::npos);
}

TEST_CASE("townsfolk: folk settings are read and checked")
{
    for (const auto& t : content().worldgen.towns.towns())
    {
        CHECK_MESSAGE(t.folk.pedestrians > 0, t.id);
        CHECK_MESSAGE(t.folk.farmWorkers > 0, t.id);
        for (const auto* list : {&t.folk.pedestrianCreatures, &t.folk.farmWorkerCreatures})
            for (const auto& id : *list)
            {
                const CreatureDef* cd = content().combat.creature(id);
                REQUIRE_MESSAGE(cd, id);
                CHECK(cd->npc);
                CHECK(cd->moveSpeed > 0.5);
            }
    }
    std::vector<std::string> errors;
    TownDatabase db;
    for (const char* bad : {R"({"id":"a","script":"s","folk":3})", R"({"id":"a","script":"s","folk":{"pedestrians":4}})",
             R"({"id":"a","script":"s","folk":{"farm_workers":1}})", R"({"id":"a","script":"s","folk":{"pedestrians":-1}})",
             R"({"id":"a","script":"s","folk":{"farm_workers":1,"farm_worker_creatures":["x"],"work_hours":[19,7]}})",
             R"({"id":"a","script":"s","folk":{"farm_workers":1,"farm_worker_creatures":["x"],"work_hours":[7]}})"})
    {
        errors.clear();
        db.parseTown(bad, "bad.json", errors);
        CHECK_MESSAGE(!errors.empty(), bad);
    }
}

TEST_CASE("day clock: hours, the sun, and the WorldTime message")
{
    DayClock c;
    c.minutes = 24.0;
    c.startHour = 8.0;
    CHECK(c.advance(8.0, 60.0) == doctest::Approx(9.0)); // 24 real minutes a day: an hour a minute
    CHECK(c.advance(23.5, 60.0) == doctest::Approx(0.5));
    CHECK(DayClock::wrap(-1.0) == doctest::Approx(23.0));
    DayClock stopped;
    stopped.minutes = 0.0;
    CHECK(stopped.advance(13.0, 1e6) == doctest::Approx(13.0));
    CHECK(sunElevationAt(6.0) == doctest::Approx(0.0f).epsilon(1e-4));
    CHECK(sunElevationAt(18.0) == doctest::Approx(0.0f).epsilon(1e-4));
    CHECK(sunElevationAt(12.0) == doctest::Approx(1.2f));
    CHECK(sunElevationAt(0.0) < 0.0f);
    CHECK(withinHours(12.0, 7.0, 19.0));
    CHECK_FALSE(withinHours(21.0, 7.0, 19.0));
    CHECK(content().config.day.minutes > 0.0); // game.json has a day

    net::WorldTime t{21.25f, 24.0f};
    auto back = net::decodeWorldTime(net::encode(t));
    REQUIRE(back);
    CHECK(back->hour == doctest::Approx(21.25f));
    CHECK(back->dayMinutes == doctest::Approx(24.0f));
    for (float bad : {24.0f, -1.0f})
    {
        net::WorldTime w{bad, 24.0f};
        CHECK_FALSE(net::decodeWorldTime(net::encode(w)));
    }
    auto p = net::encode(t);
    p.push_back(0);
    CHECK_FALSE(net::decodeWorldTime(p));
}

TEST_CASE("townsfolk: every town type's walking graph joins its roads, farms and night spot")
{
    for (const auto& def : content().worldgen.towns.towns())
    {
        OneTown w(def.id, 11);
        const auto plan = w.first();
        REQUIRE_MESSAGE(plan, def.id);
        const TownLife life = w.life(*plan);
        INFO(def.id << " " << plan->site.name);
        CHECK(life.name == plan->site.name);
        REQUIRE(life.nodes.size() >= 8);
        // Most of the town can be walked to from the square.
        CHECK(life.reachableFrom(life.square) * 10 >= life.nodes.size() * 8);
        CHECK(static_cast<int>(life.farms.size()) == plan->count("farm"));
        CHECK(!life.farms.empty());
        for (const auto& f : life.farms)
        {
            CHECK(!life.route(f.node, life.nightSpot).empty()); // workers get to town and back
            CHECK(!life.route(life.nightSpot, f.node).empty());
        }
        // The night spot is by the inn when the town has one.
        for (const auto& p : plan->parts)
            if (p.stamp->meta.town && p.stamp->meta.town->district == "civic")
            {
                const glm::vec3 at = life.nodes[life.nightSpot].pos;
                float best = 1e9f;
                for (const auto& q : plan->parts)
                    if (q.stamp->meta.town && q.stamp->meta.town->district == "civic") best = std::min(best, q.distanceToFootprint(at.x, at.z));
                CHECK(best < 16.0f);
                break;
            }
        // Routes follow links and end where asked.
        const u32 far = static_cast<u32>(life.nodes.size() - 1);
        const auto r = life.route(life.square, far);
        if (!r.empty())
        {
            CHECK(r.front() == life.square);
            CHECK(r.back() == far);
            for (size_t i = 1; i < r.size(); ++i)
            {
                const auto& links = life.nodes[r[i - 1]].links;
                CHECK(std::find(links.begin(), links.end(), r[i]) != links.end());
            }
        }
    }
}

namespace
{

struct FolkHarness
{
    JobSystem jobs;
    std::unique_ptr<sim::GameServer> server;
    std::unique_ptr<sim::BotClient> bot;
    Clock::time_point start = Clock::now();
    double nextTick = 0.0;
    u64 tick = 0;

    FolkHarness(u16 port, glm::vec2 spawn)
    {
        sim::GameServerConfig cfg;
        cfg.host.port = port;
        cfg.host.bindLoopbackOnly = true;
        cfg.host.contentHash = content().contentHash;
        cfg.host.tickRate = 20;
        cfg.allowDebugSpawn = true;
        cfg.vfs = &assets().vfs;
        cfg.startHour = 10.0;
        server = std::make_unique<sim::GameServer>(content(), 1337, jobs, cfg);
        REQUIRE(server->start());
        sim::BotConfig b;
        b.port = port;
        b.name = "walker";
        b.contentHash = content().contentHash;
        b.streamRadius = 2;
        b.stationary = true;
        b.spawn = spawn;
        bot = std::make_unique<sim::BotClient>(b);
        REQUIRE(bot->start());
    }
    bool pumpUntil(double timeout, const std::function<bool()>& done)
    {
        const double until = secondsSince(start) + timeout;
        while (secondsSince(start) < until)
        {
            const double now = secondsSince(start);
            server->service(now, tick);
            if (now >= nextTick)
            {
                server->tick(tick++, now);
                nextTick += 0.05;
            }
            bot->update(now);
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    }
};

} // namespace

TEST_CASE("townsfolk: a server wakes a town's folk, sends the time, and farm workers go home at night")
{
    // The town nearest the origin in the real world of seed 1337, and one of its farms.
    WorldGenerator gen(1337, content().worldgen, content().blockRegistry, content().stamps);
    const auto& towns = gen.placer().towns();
    std::shared_ptr<const TownPlan> plan;
    for (i32 r = 0; r <= 4 && !plan; ++r)
        for (i32 rz = -r; rz <= r && !plan; ++rz)
            for (i32 rx = -r; rx <= r && !plan; ++rx)
                if (std::max(std::abs(rx), std::abs(rz)) == r)
                    if (auto p = towns.planInRegion(rx, rz); p && p->ok() && p->count("farm") > 0 && !p->site.def->folk.farmWorkerCreatures.empty()) plan = p;
    REQUIRE(plan);
    const TownLife life = buildTownLife(*plan, [&](i32 x, i32 z)
    { return gen.surfaceHeight(x, z); });
    REQUIRE(!life.farms.empty());
    const auto& farm = life.farms.front();
    const glm::vec2 farmMid{static_cast<float>(farm.minX + farm.maxX + 1) * 0.5f, static_cast<float>(farm.minZ + farm.maxZ + 1) * 0.5f};
    INFO(plan->site.name << " (" << plan->site.def->id << ") farm at " << farmMid.x << ", " << farmMid.y);

    FolkHarness h(27262, farmMid);
    REQUIRE(h.pumpUntil(15.0, [&]
    { return h.bot->connected() && h.server->townLife(plan->site.regionX, plan->site.regionZ) != nullptr; }));
    h.pumpUntil(1.0, []
    { return false; });
    const TownDef& def = *plan->site.def;
    int pedestrians = 0, workers = 0, guards = 0;
    for (const auto& f : h.server->townFolk())
        if (f.town == plan->site.name && !f.staff) (f.guard ? guards : f.farmWorker ? workers :
                                                                                      pedestrians)++;
    CHECK(pedestrians == def.folk.pedestrians);
    CHECK(guards == def.folk.guards); // Stage 11: patrolling guards walk with them
    CHECK(workers == static_cast<int>(life.farms.size()) * def.folk.farmWorkers);

    // The clock: the bot hears the hour on joining, and again when it jumps.
    REQUIRE(h.pumpUntil(5.0, [&]
    { return h.bot->worldTime().has_value(); }));
    CHECK(h.bot->worldTime()->hour == doctest::Approx(10.0f).epsilon(0.05));
    CHECK(h.server->hourOfDay() == doctest::Approx(10.0).epsilon(0.05));

    // A worker of this farm is in its field during the day.
    auto inFarm = [&](const glm::vec3& p)
    { return p.x >= static_cast<float>(farm.minX) - 1.0f && p.x <= static_cast<float>(farm.maxX) + 2.0f && p.z >= static_cast<float>(farm.minZ) - 1.0f && p.z <= static_cast<float>(farm.maxZ) + 2.0f; };
    net::NetId worker = 0;
    for (const auto& f : h.server->townFolk())
        if (f.farmWorker && inFarm(f.position)) worker = f.id;
    REQUIRE(worker != 0);
    auto info = [&]
    {
        for (const auto& f : h.server->townFolk())
            if (f.id == worker) return f;
        return sim::GameServer::FolkInfo{};
    };
    CHECK(info().working);

    // Night falls: the worker's shift ends and it heads for town, out of the field.
    h.server->setHourOfDay(21.0);
    REQUIRE(h.pumpUntil(5.0, [&]
    { return h.bot->worldTime() && std::abs(h.bot->worldTime()->hour - 21.0f) < 0.1f; }));
    REQUIRE(h.pumpUntil(3.0, [&]
    { return !info().working; }));
    const bool left = h.pumpUntil(40.0, [&]
    { return !inFarm(info().position); });
    CHECK_MESSAGE(left, "the worker is still in its field at " << info().position.x << ", " << info().position.z);
    // Its way leads toward the night spot.
    const glm::vec3 night = life.nodes[life.nightSpot].pos;
    const glm::vec3 from{farmMid.x, 0.0f, farmMid.y};
    auto flat = [](glm::vec3 a, glm::vec3 b)
    { return glm::length(glm::vec2(a.x - b.x, a.z - b.z)); };
    // (Out of the field it may first follow the farm track round the wall.)
    CHECK(h.pumpUntil(30.0, [&]
    { return flat(info().position, night) < flat(from, night) - 5.0f; }));
}

TEST_CASE("townsfolk: day and night staff swap at the service posts; folk go to the tavern and home (Stage 11)")
{
    // The town nearest the origin of seed 1337 with a market or a temple to staff.
    WorldGenerator gen(1337, content().worldgen, content().blockRegistry, content().stamps);
    const auto& towns = gen.placer().towns();
    std::shared_ptr<const TownPlan> plan;
    for (i32 r = 0; r <= 4 && !plan; ++r)
        for (i32 rz = -r; rz <= r && !plan; ++rz)
            for (i32 rx = -r; rx <= r && !plan; ++rx)
                if (std::max(std::abs(rx), std::abs(rz)) == r)
                    if (auto p = towns.planInRegion(rx, rz); p && p->ok() && p->site.def->folk.pedestrians > 0) plan = p;
    REQUIRE(plan);
    INFO(plan->site.name << " (" << plan->site.def->id << ")");
    // A short handover limit, so a stuck walker doesn't hold the test up (restored at the end).
    auto& shifts = const_cast<GameContent&>(content()).config.shifts;
    const double limitWas = shifts.handoverLimitSeconds;
    shifts.handoverLimitSeconds = 15.0;

    FolkHarness h(27263, {static_cast<float>(plan->site.centerX) + 0.5f, static_cast<float>(plan->site.centerZ) + 0.5f});
    REQUIRE(h.pumpUntil(20.0, [&]
    { return h.bot->connected() && !h.server->servicePosts().empty(); }));
    h.pumpUntil(2.0, []
    { return false; });
    auto posts = h.server->servicePosts();
    INFO(posts.size() << " posts");
    auto vendors = h.server->vendors();
    auto isVendor = [&](net::NetId id)
    { return std::find(vendors.begin(), vendors.end(), id) != vendors.end(); };
    auto folk = [&](net::NetId id)
    {
        for (const auto& f : h.server->townFolk())
            if (f.id == id) return f;
        return sim::GameServer::FolkInfo{};
    };
    auto flat = [](glm::vec3 a, glm::vec3 b)
    { return glm::length(glm::vec2(a.x - b.x, a.z - b.z)); };

    // 10:00: the day staff hold every post, the night staff are at home.
    int trading = 0;
    for (const auto& p : posts)
    {
        REQUIRE(p.day);
        REQUIRE(p.night);
        CHECK(p.onDuty == p.day);
        CHECK(folk(p.day).staff);
        CHECK(folk(p.day).routine == "post");
        CHECK(flat(folk(p.day).position, p.position) < 2.0f);
        CHECK(folk(p.night).routine == "home");
        if (!p.vendor.empty())
        {
            ++trading;
            CHECK(isVendor(p.day));
            CHECK_FALSE(isVendor(p.night));
        }
    }
    CHECK(trading > 0);
    // Stage 11 rumors: walking townsfolk are somewhere to overhear things; far off, nothing is.
    for (const auto& f : h.server->townFolk())
        if (f.town == plan->site.name && !f.staff && !f.guard && !f.farmWorker)
        {
            CHECK((h.server->rumorPlacesAt(0, f.position) & kRumorTownsfolk) != 0);
            CHECK(h.server->rumorPlacesAt(0, f.position + glm::vec3(500.0f, 0.0f, 0.0f)) == 0);
            break;
        }

    // The post nearest the bot (creatures far out, where the ground isn't loaded, stand still).
    const glm::vec3 centre{static_cast<float>(plan->site.centerX) + 0.5f, 0.0f, static_cast<float>(plan->site.centerZ) + 0.5f};
    const auto near = *std::min_element(posts.begin(), posts.end(), [&](const auto& a, const auto& b)
    { return flat(a.position, centre) < flat(b.position, centre); });
    INFO("nearest post: " << near.creature << " at " << flat(near.position, centre) << " m");
    REQUIRE(flat(near.position, centre) < 40.0f);

    // Off duty, staff serve nobody.
    const u32 ask = h.bot->sendAction(net::ActionKind::Talk, {static_cast<i32>(posts.front().night)});
    REQUIRE(h.pumpUntil(5.0, [&]
    { return h.bot->result(ask).has_value(); }));
    CHECK_FALSE(h.bot->result(ask)->ok);
    CHECK(h.bot->result(ask)->message.find("off duty") != std::string::npos);

    // 19:30: the night staff walk in and take over; the vendor's stock goes with the post.
    h.server->setHourOfDay(19.5);
    CHECK(h.pumpUntil(40.0, [&]
    {
        for (const auto& p : h.server->servicePosts())
            if (p.onDuty != p.night) return false;
        return true;
    }));
    vendors = h.server->vendors();
    for (const auto& p : h.server->servicePosts())
    {
        CHECK(p.incoming == 0);
        if (p.vendor.empty()) continue;
        CHECK(isVendor(p.night));
        CHECK_FALSE(isVendor(p.day));
    }
    // The day staff go to the tavern for the evening, and so do the pedestrians (after work, 19:00).
    CHECK(h.pumpUntil(3.0, [&]
    { return folk(near.day).routine == "tavern"; }));
    auto everyone = [&](const char* routine)
    {
        int n = 0;
        for (const auto& f : h.server->townFolk())
            if (f.town == plan->site.name && !f.staff && !f.guard && !f.farmWorker && flat(f.position, centre) < 40.0f)
            {
                ++n;
                if (f.routine != routine) return false;
            }
        return n > 0;
    };
    CHECK(h.pumpUntil(5.0, [&]
    { return everyone("tavern"); }));

    // 23:00: home to bed. A pedestrian ends up by its home.
    h.server->setHourOfDay(23.0);
    CHECK(h.pumpUntil(5.0, [&]
    { return everyone("home") && folk(near.day).routine == "home"; }));
    net::NetId walker = 0;
    for (const auto& f : h.server->townFolk())
        if (f.town == plan->site.name && !f.staff && !f.guard && !f.farmWorker && flat(f.position, centre) < 30.0f && flat(f.home, centre) < 40.0f &&
            flat(f.position, f.home) > 10.0f)
            walker = f.id;
    if (walker)
        CHECK(h.pumpUntil(60.0, [&]
        { return flat(folk(walker).position, folk(walker).home) < 4.0f; }));
    shifts.handoverLimitSeconds = limitWas;
}
