// Gathering and crafting skills (Stage 10; docs/SKILLS.md): skills.json, the XP curve and its
// refusals, SkillSet, every shipped node and recipe naming a skill, SkillState, the save
// (character_skills, schema v6), and over real ENet XP from harvesting a node and from refining,
// crafting a part, the level-up message, and the skills after a server restart. Milestone 7: the
// requirements on nodes, recipes, part tiers and upgrades, the XP falloff and the perks.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/items/Crafting.h"
#include "bq/net/SkillMessages.h"
#include "bq/persist/CharacterStore.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/skills/Skills.h"
#include "bq/vfs/AssetSystem.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <thread>

using namespace bq;

namespace
{

struct Harness
{
    vfs::AssetSystem assets;
    std::optional<GameContent> content;
    JobSystem jobs;
    std::unique_ptr<sim::GameServer> server;
    std::vector<std::unique_ptr<sim::BotClient>> bots;
    Clock::time_point start = Clock::now();
    double nextTick = 0.0;
    u64 tick = 0;
    u16 port;
    std::filesystem::path dataDir; // set: a persistent server (restart() keeps the saves)
    std::function<void(sim::GameServerConfig&)> tweak;

    explicit Harness(u16 p, std::filesystem::path dir = {}, std::function<void(sim::GameServerConfig&)> t = {}) : port(p), dataDir(std::move(dir)), tweak(std::move(t))
    {
        REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
        std::string err;
        content = loadGameContent(assets.vfs, &err);
        REQUIRE_MESSAGE(content, err);
        startServer();
    }
    void restart()
    {
        bots.clear();
        server->shutdown();
        server.reset();
        startServer();
    }
    void startServer()
    {
        sim::GameServerConfig cfg;
        cfg.host.port = port;
        cfg.host.bindLoopbackOnly = true;
        cfg.host.contentHash = content->contentHash;
        cfg.host.tickRate = 20;
        cfg.allowDebugSpawn = true;
        cfg.devCommands = true;
        cfg.devVendors = true;
        cfg.starterKit = sim::demoStarterKit();
        cfg.vfs = &assets.vfs;
        cfg.dataDir = dataDir;
        if (tweak) tweak(cfg);
        server = std::make_unique<sim::GameServer>(*content, 1337, jobs, cfg);
        REQUIRE(server->start());
    }
    sim::BotClient& addBot(const char* name, glm::vec2 spawn)
    {
        sim::BotConfig b;
        b.port = port;
        b.name = name;
        b.contentHash = content->contentHash;
        b.streamRadius = 2;
        b.stationary = true;
        b.spawn = spawn;
        bots.push_back(std::make_unique<sim::BotClient>(b));
        REQUIRE(bots.back()->start());
        return *bots.back();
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
            for (auto& b : bots) b->update(now);
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    }
    net::ActionResult act(sim::BotClient& b, net::ActionKind kind, std::vector<i32> ints = {}, std::vector<std::string> strs = {})
    {
        const u32 id = b.sendAction(kind, std::move(ints), std::move(strs));
        REQUIRE(pumpUntil(5.0, [&]
        { return b.result(id).has_value(); }));
        pumpUntil(0.15, []
        { return false; });
        return *b.result(id);
    }
};

const GameContent& content()
{
    static vfs::AssetSystem assets;
    static std::optional<GameContent> c;
    if (!c)
    {
        REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
        std::string err;
        c = loadGameContent(assets.vfs, &err);
        REQUIRE_MESSAGE(c, err);
    }
    return *c;
}

} // namespace

TEST_CASE("skills: skills.json, the XP curve, SkillSet, nodes and recipes, SkillState and the save")
{
    const GameContent& c = content();
    const SkillDatabase& db = c.skills;
    REQUIRE(db.skills().size() == 10);
    for (const char* id : {"mining", "woodcutting", "foraging", "fishing", "smithing", "carpentry", "tailoring", "enchanting", "cooking", "alchemy"})
        CHECK_MESSAGE(db.find(id), id);
    CHECK(db.find("mining")->kind == "gathering");
    CHECK(db.find("smithing")->kind == "crafting");
    CHECK(db.find("fishing")->kind == "gathering"); // Stage 15 (test_fishing.cpp)

    // The curve: 50 XP to level 2, then 10 % more each level; levels 1..50.
    CHECK(db.maxLevel() == 50);
    CHECK(db.xpToNext(1) == 50);
    CHECK(db.xpToNext(2) == 55);
    CHECK(db.xpToNext(50) == 0);
    CHECK(db.xpForLevel(1) == 0);
    CHECK(db.xpForLevel(2) == 50);
    CHECK(db.xpForLevel(3) == 105);
    CHECK(db.levelOf(0) == 1);
    CHECK(db.levelOf(49) == 1);
    CHECK(db.levelOf(50) == 2);
    CHECK(db.levelOf(104) == 2);
    CHECK(db.levelOf(105) == 3);
    CHECK(db.levelOf(db.xpCap()) == 50);
    CHECK(db.levelOf(db.xpCap() - 1) == 49);
    CHECK(db.levelOf(~0ull) == 50);
    for (int l = 1; l < 50; ++l) CHECK(db.xpForLevel(l + 1) == db.xpForLevel(l) + db.xpToNext(l));

    // Parts train their material's skill; upgrades smithing, runes enchanting.
    CHECK(db.partSkill("metal")->id == "smithing");
    CHECK(db.partSkill("relic")->id == "smithing");
    CHECK(db.partSkill("wood")->id == "carpentry");
    CHECK(db.partSkill("hide")->id == "tailoring");
    CHECK(db.partSkill("gem")->id == "enchanting");
    CHECK(db.partXpPerTier() == 6);
    CHECK(db.upgradeAward().skill == "smithing");
    CHECK(db.affixAward().skill == "enchanting");

    // Every shipped gather node and recipe trains a skill.
    for (const auto& b : c.blocks)
        if (b.gather)
        {
            CHECK_MESSAGE(db.find(b.gather->skill), b.name);
            CHECK_MESSAGE(b.gather->xp > 0, b.name);
        }
    for (const auto& r : c.items.recipes())
    {
        CHECK_MESSAGE(db.find(r.skill), r.id);
        CHECK_MESSAGE(r.xp > 0, r.id);
    }
    CHECK(c.items.recipe("smelt_copper")->skill == "smithing");
    CHECK(c.items.recipe("brew_healing")->skill == "alchemy");

    // SkillSet: levels up, says so once, stops at the cap, ignores unknown skills.
    SkillSet s;
    CHECK(s.level(db, "mining") == 1);
    CHECK(s.add(db, "mining", 49) == 0);
    CHECK(s.add(db, "mining", 1) == 2);
    CHECK(s.add(db, "mining", 1) == 0);
    CHECK(s.xp("mining") == 51);
    CHECK(s.add(db, "sailing", 100) == 0);
    CHECK(s.xp("sailing") == 0);
    CHECK(s.add(db, "cooking", 0xFFFFFFFFu) == 50);
    CHECK(s.xp("cooking") == db.xpCap());
    CHECK(s.add(db, "cooking", 10) == 0);
    CHECK(s.xp("cooking") == db.xpCap());

    // Refused: a bad kind, a skill twice, a category trained twice, an unknown award skill, bad curves.
    SkillDatabase bad;
    std::string err;
    CHECK_FALSE(bad.parse(R"({"skills": [{"id": "a", "kind": "fishing"}]})", &err));
    CHECK(err.find("kind") != std::string::npos);
    CHECK_FALSE(bad.parse(R"({"skills": [{"id": "a"}, {"id": "a"}]})", &err));
    CHECK_FALSE(bad.parse(R"({"skills": [{"id": "a", "materials": ["wood"]}, {"id": "b", "materials": ["wood"]}]})", &err));
    CHECK_FALSE(bad.parse(R"({"upgrade": {"skill": "nope", "xp": 1}, "skills": []})", &err));
    CHECK_FALSE(bad.parse(R"({"max_level": 1})", &err));
    CHECK_FALSE(bad.parse(R"({"xp": {"first": 10, "growth": 0.5}})", &err));
    REQUIRE(bad.parse(R"({"max_level": 5, "xp": {"first": 10, "growth": 1}, "skills": [{"id": "a"}]})", &err));
    CHECK(bad.xpCap() == 40);

    // SkillState round trip and refusals.
    net::SkillState m;
    m.full = true;
    m.skills = {{"mining", 51}, {"cooking", 123456}};
    const auto d = net::decodeSkillState(net::encode(m));
    REQUIRE(d);
    CHECK(d->full);
    REQUIRE(d->skills.size() == 2);
    CHECK(d->skills[1].skill == "cooking");
    CHECK(d->skills[1].xp == 123456);
    auto cut = net::encode(m);
    cut.pop_back();
    CHECK_FALSE(net::decodeSkillState(cut));
    auto badFull = net::encode(m);
    badFull[1] = 2;
    CHECK_FALSE(net::decodeSkillState(badFull));

    // The save (character_skills, schema v6).
    persist::Database pdb;
    REQUIRE(pdb.open(":memory:"));
    REQUIRE(persist::store::migrate(pdb));
    REQUIRE(persist::store::upsertAccount(pdb, {"crafter", "Crafter", "", "", 0, 0}));
    persist::CharacterRecord rec;
    rec.skills = {{"cooking", 900}, {"mining", 51}};
    const persist::store::SaveRow row{"crafter", rec, false};
    REQUIRE(persist::store::saveCharacters(pdb, std::span(&row, 1)));
    auto back = persist::store::loadCharacter(pdb, "crafter");
    REQUIRE(back);
    CHECK(back->skills == rec.skills);
    rec.skills = {{"mining", 60}}; // a later save replaces them
    const persist::store::SaveRow row2{"crafter", rec, false};
    REQUIRE(persist::store::saveCharacters(pdb, std::span(&row2, 1)));
    back = persist::store::loadCharacter(pdb, "crafter");
    REQUIRE(back);
    CHECK(back->skills == rec.skills);
    // A database already at v6 without the table (earlier Stage 10 builds) gets it.
    REQUIRE(pdb.exec("DROP TABLE character_skills;"));
    REQUIRE(persist::store::migrate(pdb));
    REQUIRE(persist::store::saveCharacters(pdb, std::span(&row2, 1)));
}

TEST_CASE("skills over the network: harvesting and crafting give XP, a level-up, and a restart keeps them")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_skills";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    {
        Harness h(27299, dir);
        const SkillDatabase& sdb = h.content->skills;
        auto* a = &h.addBot("Crafter", {0.5f, 0.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a->connected() && a->haveInventory() && a->haveSkills(); }));
        REQUIRE(h.pumpUntil(20.0, [&]
        { return h.server->world().columnReadyAt(a->position().x, a->position().z); }));
        h.pumpUntil(1.5, []
        { return false; });
        CHECK(a->skills().all().empty());

        // Harvesting copper ore: Mining XP.
        const glm::vec3 pa = a->position();
        const glm::ivec3 ore{static_cast<i32>(std::floor(pa.x)) + 1, static_cast<i32>(std::floor(pa.y)), static_cast<i32>(std::floor(pa.z)) - 1};
        REQUIRE(h.server->world().setVoxel(ore.x, ore.y, ore.z, Voxel::make(*h.content->blockRegistry.find("copper_ore"))));
        const u32 copper = a->inventory().count("copper_ore");
        REQUIRE(h.act(*a, net::ActionKind::GatherStart, {ore.x, ore.y, ore.z}).ok);
        REQUIRE(h.pumpUntil(8.0, [&]
        { return a->inventory().count("copper_ore") > copper && a->skills().xp("mining") == 8; }));

        // Refining oak planks: 4 Carpentry XP each; the 13th passes 50, level 2, and says so.
        CHECK_FALSE(h.act(*a, net::ActionKind::Refine, {}).ok); // no recipe: refused, no XP
        auto refine = [&](const char* recipe)
        {
            const u32 id = a->sendAction(net::ActionKind::Refine, {}, {recipe});
            REQUIRE(h.pumpUntil(5.0, [&]
            { return a->result(id).has_value(); }));
            return *a->result(id);
        };
        for (int i = 0; i < 12; ++i) REQUIRE(refine("oak_planks").ok);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return a->skills().xp("carpentry") == 48; }));
        CHECK(a->skills().level(sdb, "carpentry") == 1);
        REQUIRE(refine("oak_planks").ok);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return a->skills().xp("carpentry") == 52; }));
        CHECK(a->skills().level(sdb, "carpentry") == 2);
        REQUIRE(h.pumpUntil(2.0, [&]
        { return std::find(a->messages().begin(), a->messages().end(), "Your Carpentry is now level 2") != a->messages().end(); }));

        // A part in oak at a workbench: Carpentry 6 per tier (oak is tier 1).
        REQUIRE(h.server->world().setVoxel(ore.x, ore.y, ore.z, Voxel::make(*h.content->blockRegistry.find("workbench"))));
        h.pumpUntil(0.3, []
        { return false; });
        const u32 id = a->sendAction(net::ActionKind::CraftPart, {}, {"hilt", "oak"});
        REQUIRE(h.pumpUntil(5.0, [&]
        { return a->result(id).has_value(); }));
        REQUIRE_MESSAGE(a->result(id)->ok, a->result(id)->message);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return a->skills().xp("carpentry") == 58; }));
        CHECK(a->skills().xp("mining") == 8);

        // A restart keeps them; the full list arrives at join.
        a->stop();
        REQUIRE(h.pumpUntil(5.0, [&]
        { return h.server->playerCount() == 0; }));
        h.restart();
        a = &h.addBot("Crafter", {0.5f, 0.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a->connected() && a->haveSkills(); }));
        CHECK(a->skills().xp("carpentry") == 58);
        CHECK(a->skills().xp("mining") == 8);
        CHECK(a->skills().all().size() == 2);
        a->stop();
        h.pumpUntil(0.5, []
        { return false; });
        h.server->shutdown();
    }
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("skills: requirements, the XP falloff and perks (milestone 7)")
{
    const GameContent& c = content();
    const SkillDatabase& db = c.skills;
    // Part tiers and upgrade steps.
    CHECK(db.tierLevel(1) == 1);
    CHECK(db.tierLevel(2) == 1);
    CHECK(db.tierLevel(3) == 3);
    CHECK(db.tierLevel(5) == 8);
    CHECK(db.tierLevel(9) == 8); // past the list: its last
    CHECK(db.upgradeLevel(1) == 1);
    CHECK(db.upgradeLevel(2) == 2);
    CHECK(db.upgradeLevel(5) == 8);
    // Shipped requirements.
    CHECK(c.blocks[*c.blockRegistry.find("iron_ore")].gather->minLevel == 2);
    CHECK(c.blocks[*c.blockRegistry.find("copper_ore")].gather->minLevel == 1);
    CHECK(c.items.recipe("smelt_steel")->minLevel == 3);
    CHECK(c.items.recipe("oak_planks")->minLevel == 1);
    for (const char* station : {"workbench", "forge", "runeforge", "campfire", "alchemy_table"})
        CHECK_MESSAGE(c.items.recipe(station)->minLevel == 1, station); // a new character can build every station

    // Falloff: full up to 5 levels over, then 10 % less per level, none from 15 over.
    CHECK(db.scaledXp(100, 1, 1) == 100);
    CHECK(db.scaledXp(100, 6, 1) == 100);
    CHECK(db.scaledXp(100, 7, 1) == 90);
    CHECK(db.scaledXp(100, 11, 1) == 50);
    CHECK(db.scaledXp(100, 16, 1) == 0);
    CHECK(db.scaledXp(100, 30, 1) == 0);
    CHECK(db.scaledXp(100, 12, 5) == 80); // 7 over a level-5 recipe

    // Perks: 1 % per level over, capped.
    CHECK(db.speedBonus(0) == 0.0);
    CHECK(db.speedBonus(10) == doctest::Approx(0.1));
    CHECK(db.speedBonus(49) == doctest::Approx(0.4));
    CHECK(db.yieldChance(-3) == 0.0);
    CHECK(db.yieldChance(20) == doctest::Approx(0.2));
    CHECK(db.yieldChance(49) == doctest::Approx(0.3));
    CHECK(db.masterworkChance(49) == doctest::Approx(0.2));

    // Refused.
    SkillDatabase bad;
    std::string err;
    CHECK_FALSE(bad.parse(R"({"tier_levels": [5, 3]})", &err));
    CHECK(err.find("tier_levels") != std::string::npos);
    CHECK_FALSE(bad.parse(R"({"tier_levels": []})", &err));
    CHECK_FALSE(bad.parse(R"({"max_level": 10, "tier_levels": [1, 20]})", &err));
    CHECK_FALSE(bad.parse(R"({"upgrade": {"levels": [0]}})", &err));
    CHECK_FALSE(bad.parse(R"({"xp_falloff": {"grace": -1}})", &err));
    CHECK_FALSE(bad.parse(R"({"perks": {"max_speed": 0.95}})", &err));
    CHECK_FALSE(bad.parse(R"({"perks": {"yield_per_level": 2}})", &err));
}

TEST_CASE("skills over the network: requirements refuse, a dev command sets levels, perks pay out")
{
    // Every perk roll comes out 0: a perk with any chance at all happens.
    Harness h(27300, {}, [](sim::GameServerConfig& cfg)
    { cfg.perkRoll = 0.0; });
    const GameContent& c = *h.content;
    const auto& reg = c.blockRegistry;
    sim::BotClient& a = h.addBot("Apprentice", {0.5f, 0.5f});
    REQUIRE(h.pumpUntil(20.0, [&]
    { return a.connected() && a.haveInventory() && a.haveSkills(); }));
    REQUIRE(h.pumpUntil(20.0, [&]
    { return h.server->world().columnReadyAt(a.position().x, a.position().z); }));
    h.pumpUntil(1.5, []
    { return false; });
    const glm::vec3 pa = a.position();
    const i32 fx = static_cast<i32>(std::floor(pa.x)), fy = static_cast<i32>(std::floor(pa.y)), fz = static_cast<i32>(std::floor(pa.z));
    auto set = [&](glm::ivec3 at, const char* block)
    { REQUIRE(h.server->world().setVoxel(at.x, at.y, at.z, Voxel::make(*reg.find(block)))); };
    set({fx - 1, fy, fz - 1}, "workbench");
    set({fx, fy, fz - 2}, "forge");
    const glm::ivec3 node{fx + 1, fy, fz - 1};
    auto refine = [&](const char* recipe)
    { return h.act(a, net::ActionKind::Refine, {}, {recipe}); };
    auto gather = [&](const char* block)
    {
        set(node, block);
        h.pumpUntil(0.2, []
        { return false; });
        return h.act(a, net::ActionKind::GatherStart, {node.x, node.y, node.z});
    };

    // ---- Requirements: pine wants Woodcutting 2, iron ingots Smithing 2.
    auto r = gather("pine_log");
    CHECK_FALSE(r.ok);
    CHECK(r.message == "Needs Woodcutting 2");
    r = refine("smelt_iron");
    CHECK_FALSE(r.ok);
    CHECK(r.message == "Needs Smithing 2");
    // The dev command (this server has dev commands on) lifts them.
    CHECK_FALSE(h.act(a, net::ActionKind::SetSkill, {5}, {"sailing"}).ok); // no such skill
    REQUIRE(h.act(a, net::ActionKind::SetSkill, {2}, {"woodcutting"}).ok);
    REQUIRE(h.act(a, net::ActionKind::SetSkill, {2}, {"smithing"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.skills().level(c.skills, "woodcutting") == 2 && a.skills().level(c.skills, "smithing") == 2; }));
    const u32 pine = a.inventory().count("pine_log");
    REQUIRE(gather("pine_log").ok);
    REQUIRE(h.pumpUntil(8.0, [&]
    { return a.inventory().count("pine_log") > pine; }));
    REQUIRE(h.pumpUntil(2.0, [&]
    { return a.skills().xp("woodcutting") == c.skills.xpForLevel(2) + 10; })); // at the requirement: full XP
    const auto& pineDrop = c.blocks[*reg.find("pine_log")].gather->drops.front();
    CHECK(a.inventory().count("pine_log") - pine <= pineDrop.max); // no perk yet
    REQUIRE(refine("smelt_iron").ok);

    // ---- Perks at Mining 30 on copper (29 over): a bonus ore, and no XP (far above it).
    REQUIRE(h.act(a, net::ActionKind::SetSkill, {30}, {"mining"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.skills().level(c.skills, "mining") == 30; }));
    const u64 miningXp = a.skills().xp("mining");
    const u32 copper = a.inventory().count("copper_ore");
    REQUIRE(gather("copper_ore").ok);
    REQUIRE(h.pumpUntil(8.0, [&]
    { return a.inventory().count("copper_ore") > copper; }));
    CHECK(a.inventory().count("copper_ore") - copper >= 2); // 1-2, plus one
    h.pumpUntil(0.5, []
    { return false; });
    CHECK(a.skills().xp("mining") == miningXp);

    // ---- Refining at Carpentry 30: one more plank than the recipe makes.
    REQUIRE(h.act(a, net::ActionKind::SetSkill, {30}, {"carpentry"}).ok);
    h.pumpUntil(0.3, []
    { return false; });
    const u32 planks = a.inventory().count("planks");
    r = refine("oak_planks");
    REQUIRE(r.ok);
    CHECK(r.message.find("(+1 ") != std::string::npos);
    REQUIRE(h.pumpUntil(2.0, [&]
    { return a.inventory().count("planks") == planks + 5; }));

    // ---- A part, then masterwork: a staff from an oak shaft comes out +1.
    REQUIRE(h.act(a, net::ActionKind::CraftPart, {}, {"staff_shaft", "oak"}).ok);
    REQUIRE(h.pumpUntil(2.0, [&]
    { return a.inventory().count("staff_shaft", "oak") == 2; })); // the bonus part
    int shaft = -1;
    for (int i = 0; i < kInventorySlots; ++i)
        if (const auto* st = std::get_if<ItemStack>(&a.inventory().at(i)); st && st->item == "staff_shaft") shaft = i;
    REQUIRE(shaft >= 0);
    r = h.act(a, net::ActionKind::Assemble, {shaft, -1}, {"staff"});
    REQUIRE_MESSAGE(r.ok, r.message);
    CHECK(r.message.find("masterwork") != std::string::npos);
    int staff = -1;
    REQUIRE(h.pumpUntil(2.0, [&]
    {
        for (int i = 0; i < kInventorySlots; ++i)
            if (const GearInstance* g = a.inventory().gearAt(i); g && g->gear == "staff") staff = i;
        return staff >= 0;
    }));
    CHECK(a.inventory().gearAt(staff)->upgrade == 1);

    // ---- Upgrading to +2 wants Smithing 2 (we have it), to +3 Smithing 4.
    REQUIRE(refine("oak_planks").ok);
    REQUIRE(refine("oak_planks").ok);
    r = h.act(a, net::ActionKind::Upgrade, {staff});
    REQUIRE_MESSAGE(r.ok, r.message);
    r = h.act(a, net::ActionKind::Upgrade, {staff});
    CHECK_FALSE(r.ok);
    CHECK(r.message == "Needs Smithing 4");

    a.stop();
    h.pumpUntil(0.3, []
    { return false; });
    h.server->shutdown();
}

TEST_CASE("Known recipes: basic ones for all, the rest from scrolls sold by trainers; RecipeState and the save (milestone 9)")
{
    const GameContent& c = content();
    const ItemDatabase& db = c.items;
    // Every recipe a character has to learn has a scroll, and something sells or drops it.
    std::set<std::string> taught;
    for (const auto& i : db.items())
        if (!i.teaches.empty())
        {
            REQUIRE_MESSAGE(db.recipe(i.teaches), i.id);
            CHECK_FALSE(db.recipe(i.teaches)->basic);
            taught.insert(i.teaches);
        }
    for (const auto& r : db.recipes())
        if (!r.basic) CHECK_MESSAGE(taught.contains(r.id), r.id);
    CHECK_FALSE(db.recipe("smelt_gravesteel")->basic);
    CHECK(db.recipe("smelt_steel")->basic);
    CHECK(db.recipe("oak_planks")->basic);
    CHECK(db.item("recipe_gravesteel")->teaches == "smelt_gravesteel");
    std::set<std::string> sold;
    for (const auto& v : db.vendors())
        for (const auto& s : v.sells)
            if (const StackItemDef* d = db.item(s.item); d && !d->teaches.empty()) sold.insert(d->teaches);
    for (const auto& r : taught) CHECK_MESSAGE(sold.contains(r), r);

    // RecipeState.
    net::RecipeState m;
    m.full = true;
    m.recipes = {"brew_mana", "smelt_gravesteel"};
    const auto d = net::decodeRecipeState(net::encode(m));
    REQUIRE(d);
    CHECK(d->full);
    CHECK(d->recipes == m.recipes);
    auto cut = net::encode(m);
    cut.pop_back();
    CHECK_FALSE(net::decodeRecipeState(cut));

    // character_recipes (schema v6).
    persist::Database pdb;
    REQUIRE(pdb.open(":memory:"));
    REQUIRE(persist::store::migrate(pdb));
    REQUIRE(persist::store::upsertAccount(pdb, {"scholar", "Scholar", "", "", 0, 0}));
    persist::CharacterRecord rec;
    rec.recipes = {"brew_mana", "rune_woodsman"};
    const persist::store::SaveRow row{"scholar", rec, false};
    REQUIRE(persist::store::saveCharacters(pdb, std::span(&row, 1)));
    const auto back = persist::store::loadCharacter(pdb, "scholar");
    REQUIRE(back);
    CHECK(back->recipes == rec.recipes);
}

TEST_CASE("Known recipes over the network: refused until a scroll teaches it, then crafted, and kept over a restart")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_recipes";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    {
        Harness h(27302, dir, [](sim::GameServerConfig& cfg)
        { cfg.starterKit.push_back({"recipe_mana_potion", {}, 2}); });
        const auto& reg = h.content->blockRegistry;
        auto* a = &h.addBot("Scholar", {0.5f, 0.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a->connected() && a->haveInventory() && a->haveSkills(); }));
        REQUIRE(h.pumpUntil(20.0, [&]
        { return h.server->world().columnReadyAt(a->position().x, a->position().z); }));
        h.pumpUntil(1.5, []
        { return false; });
        CHECK(a->recipes().empty());
        const glm::vec3 pa = a->position();
        const glm::ivec3 table{static_cast<i32>(std::floor(pa.x)) + 1, static_cast<i32>(std::floor(pa.y)), static_cast<i32>(std::floor(pa.z)) - 1};
        REQUIRE(h.server->world().setVoxel(table.x, table.y, table.z, Voxel::make(*reg.find("alchemy_table"))));
        h.pumpUntil(0.3, []
        { return false; });

        // Not known yet: refused, nothing used up.
        const u32 vials = a->inventory().count("clay_vial");
        auto r = h.act(*a, net::ActionKind::Refine, {}, {"brew_mana"});
        CHECK_FALSE(r.ok);
        CHECK(r.message.find("don't know how to make Minor Mana Potion") != std::string::npos);
        CHECK(a->inventory().count("clay_vial") == vials);
        CHECK(h.act(*a, net::ActionKind::Refine, {}, {"brew_healing"}).ok); // a basic one works

        // The scroll teaches it (and is used up); a second one is refused and kept.
        int scroll = -1;
        for (int i = 0; i < kInventorySlots; ++i)
            if (const auto* st = std::get_if<ItemStack>(&a->inventory().at(i)); st && st->item == "recipe_mana_potion") scroll = i;
        REQUIRE(scroll >= 0);
        r = h.act(*a, net::ActionKind::UseItem, {scroll});
        REQUIRE_MESSAGE(r.ok, r.message);
        REQUIRE(h.pumpUntil(2.0, [&]
        { return a->recipes().contains("brew_mana") && a->inventory().count("recipe_mana_potion") == 1; }));
        REQUIRE(h.pumpUntil(2.0, [&]
        { return std::find(a->messages().begin(), a->messages().end(), "You learned to make Minor Mana Potion") != a->messages().end(); }));
        r = h.act(*a, net::ActionKind::UseItem, {scroll});
        CHECK_FALSE(r.ok);
        CHECK(r.message.find("already know") != std::string::npos);
        CHECK(a->inventory().count("recipe_mana_potion") == 1);
        const u32 mana = a->inventory().count("minor_mana_potion");
        r = h.act(*a, net::ActionKind::Refine, {}, {"brew_mana"});
        REQUIRE_MESSAGE(r.ok, r.message);
        REQUIRE(h.pumpUntil(2.0, [&]
        { return a->inventory().count("minor_mana_potion") > mana; }));

        // A restart keeps it.
        a->stop();
        REQUIRE(h.pumpUntil(5.0, [&]
        { return h.server->playerCount() == 0; }));
        h.restart();
        a = &h.addBot("Scholar", {0.5f, 0.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a->connected() && a->haveSkills() && !a->recipes().empty(); }));
        CHECK(a->recipes() == std::set<std::string>{"brew_mana"});
        a->stop();
        h.pumpUntil(0.3, []
        { return false; });
        h.server->shutdown();
    }
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Recipe add-ins: variants, names, bonuses, and refining with them (milestone 10)")
{
    const GameContent& c = content();
    const ItemDatabase& db = c.items;
    const RecipeDef* brew = db.recipe("brew_healing");
    REQUIRE(brew);
    CHECK(brew->addInSlots == 2);
    REQUIRE(brew->addIn("ruby"));
    CHECK(brew->addIn("ruby")->variant == "potent");
    CHECK_FALSE(brew->addIn("coal"));
    CHECK(db.recipe("oak_planks")->addInSlots == 0);

    // Variant strings: sorted, unique, '+'.
    CHECK(ItemDatabase::joinVariant({"potent", "clarifying", "potent"}) == "clarifying+potent");
    CHECK(ItemDatabase::splitVariant("clarifying+potent") == std::vector<std::string>{"clarifying", "potent"});
    CHECK(ItemDatabase::splitVariant("").empty());
    CHECK(db.displayName("minor_healing_potion", "clarifying+potent") == "Clarifying Potent Minor Healing Potion");
    CHECK(db.displayName("minor_healing_potion", "") == "Minor Healing Potion");
    CHECK(db.displayName("minor_healing_potion", "nonsense") == "Minor Healing Potion");
    const StackItemDef* potion = db.item("minor_healing_potion");
    const ConsumableDef plain = db.consumable(*potion, "");
    const ConsumableDef both = db.consumable(*potion, "clarifying+potent");
    CHECK(both.heal == doctest::Approx(plain.heal + 40.0));
    CHECK(both.mana == doctest::Approx(plain.mana + 25.0));
    CHECK(both.cooldownGroup == plain.cooldownGroup);

    // Refining: inputs and add-ins taken, the output a variant stack apart from plain ones.
    Inventory inv;
    for (const ItemStack& s : std::vector<ItemStack>{{"clay_vial", {}, 3}, {"wildflower", {}, 6}, {"ruby", {}, 1}, {"amethyst_shard", {}, 1}, {"minor_healing_potion", {}, 2}})
        REQUIRE(inv.add(s, db) == 0);
    auto r = refine(inv, db, *brew, {brew->addIn("ruby"), brew->addIn("amethyst_shard")});
    REQUIRE_MESSAGE(r.ok, r.error);
    CHECK(r.produced == "Clarifying Potent Minor Healing Potion");
    CHECK(inv.count("ruby") == 0);
    CHECK(inv.count("amethyst_shard") == 0);
    CHECK(inv.count("clay_vial") == 2);
    CHECK(inv.count("minor_healing_potion", "clarifying+potent") == 1);
    CHECK(inv.count("minor_healing_potion") == 2); // the plain ones
    r = refine(inv, db, *brew, {brew->addIn("ruby")});
    CHECK_FALSE(r.ok); // no ruby left: nothing taken
    CHECK(inv.count("clay_vial") == 2);
}

TEST_CASE("Recipe add-ins over the network: chosen with the recipe, refused when wrong, the variant used up")
{
    Harness h(27303); // the demo kit has rubies, amethyst, vials and wildflowers
    const auto& reg = h.content->blockRegistry;
    sim::BotClient& a = h.addBot("Brewer", {0.5f, 0.5f});
    REQUIRE(h.pumpUntil(20.0, [&]
    { return a.connected() && a.haveInventory(); }));
    REQUIRE(h.pumpUntil(20.0, [&]
    { return h.server->world().columnReadyAt(a.position().x, a.position().z); }));
    h.pumpUntil(1.5, []
    { return false; });
    const glm::vec3 pa = a.position();
    const glm::ivec3 table{static_cast<i32>(std::floor(pa.x)) + 1, static_cast<i32>(std::floor(pa.y)), static_cast<i32>(std::floor(pa.z)) - 1};
    REQUIRE(h.server->world().setVoxel(table.x, table.y, table.z, Voxel::make(*reg.find("alchemy_table"))));
    h.pumpUntil(0.3, []
    { return false; });

    const u32 rubies = a.inventory().count("ruby"), shards = a.inventory().count("amethyst_shard");
    REQUIRE(rubies >= 1);
    REQUIRE(shards >= 1);
    // Refused: not an add-in of this recipe, the same one twice, an add-in where none go.
    auto r = h.act(a, net::ActionKind::Refine, {}, {"brew_healing", "coal"});
    CHECK_FALSE(r.ok);
    CHECK(r.message.find("can't go into") != std::string::npos);
    CHECK_FALSE(h.act(a, net::ActionKind::Refine, {}, {"brew_healing", "ruby", "ruby"}).ok);
    r = h.act(a, net::ActionKind::Refine, {}, {"oak_planks", "ruby"});
    CHECK_FALSE(r.ok);
    CHECK(r.message.find("can't go into Oak Planks") != std::string::npos);
    CHECK(a.inventory().count("ruby") == rubies);

    // Both add-ins: one potion, Clarifying and Potent.
    r = h.act(a, net::ActionKind::Refine, {}, {"brew_healing", "ruby", "amethyst_shard"});
    REQUIRE_MESSAGE(r.ok, r.message);
    CHECK(r.message.find("Clarifying Potent Minor Healing Potion") != std::string::npos);
    REQUIRE(h.pumpUntil(2.0, [&]
    { return a.inventory().count("minor_healing_potion", "clarifying+potent") == 1; }));
    CHECK(a.inventory().count("ruby") == rubies - 1);
    CHECK(a.inventory().count("amethyst_shard") == shards - 1);

    // Using it takes the variant stack, not a plain one.
    int slot = -1;
    for (int i = 0; i < kInventorySlots; ++i)
        if (const auto* st = std::get_if<ItemStack>(&a.inventory().at(i)); st && st->item == "minor_healing_potion" && !st->variant.empty()) slot = i;
    REQUIRE(slot >= 0);
    const u32 plain = a.inventory().count("minor_healing_potion");
    r = h.act(a, net::ActionKind::UseItem, {slot});
    REQUIRE_MESSAGE(r.ok, r.message);
    REQUIRE(h.pumpUntil(2.0, [&]
    { return a.inventory().count("minor_healing_potion", "clarifying+potent") == 0; }));
    CHECK(a.inventory().count("minor_healing_potion") == plain);

    a.stop();
    h.pumpUntil(0.3, []
    { return false; });
    h.server->shutdown();
}
