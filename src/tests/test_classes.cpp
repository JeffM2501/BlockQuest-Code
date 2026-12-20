// Stage 14: classes in three tiers (a base class, a Path, House, Guild or School at 10, a
// specialization at 20), shared kits, the level cap of 30, and old saves whose specialization is gone.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/items/ActionBar.h"
#include "bq/items/Crafting.h"
#include "bq/items/GearRoller.h"
#include "bq/persist/CharacterStore.h"
#include "bq/script/ScriptHost.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/sim/Replication.h"
#include "bq/vfs/AssetSystem.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <thread>

using namespace bq;

namespace
{

CombatDatabase parseClasses(const char* json, std::vector<std::string>& errors)
{
    CombatDatabase db;
    db.parse(json, "test", errors);
    db.validate(nullptr, errors);
    return db;
}

bool knows(const CombatDatabase& db, const char* starter, const char* spec, int level, const char* ability)
{
    for (const AbilityDef* a : db.knownAbilities(starter, spec, level))
        if (a->id == ability) return true;
    return false;
}

} // namespace

TEST_CASE("Classes: three tiers, shared kits and their checks (Stage 14 milestone 1)")
{
    std::vector<std::string> errors;
    const auto db = parseClasses(R"({
        "progression": { "level_cap": 6, "spec_level": 2, "spec2_level": 4, "xp_to_next": [1, 2, 3, 4, 5] },
        "classes": [
          { "id": "fighter", "tier": 1, "stats": { "damage": 1 }, "abilities": [ { "level": 1, "ability": "a1" } ] },
          { "id": "might", "tier": 2, "parent": "fighter", "unlock_level": 2, "stats": { "damage": 2 },
            "abilities": [ { "level": 2, "ability": "a2" } ] },
          { "id": "nature", "tier": 2, "parent": "fighter", "unlock_level": 2 },
          { "id": "knight", "tier": 3, "parent": "might", "unlock_level": 4, "stats": { "damage": 4 },
            "abilities": [ { "level": 4, "ability": "a3" } ] },
          { "id": "ranger", "tier": 3, "parent": "nature", "unlock_level": 4, "kit": "ranger_core" }
        ],
        "kits": [ { "id": "ranger_core", "stats": { "damage": 8 }, "per_level": { "damage": 1 },
                    "abilities": [ { "level": 5, "ability": "a4" } ] } ],
        "abilities": [ { "id": "a1", "kind": "self" }, { "id": "a2", "kind": "self" }, { "id": "a3", "kind": "self" },
                       { "id": "a4", "kind": "self" } ]
    })",
        errors);
    REQUIRE_MESSAGE(errors.empty(), (errors.empty() ? std::string() : errors.front()));
    CHECK(db.progression().spec2Level == 4);
    CHECK(db.kits().size() == 1);

    // The line below a starter, from tier 2 down; nothing for a line that isn't the starter's.
    auto line = db.lineage("fighter", "knight");
    REQUIRE(line.size() == 2);
    CHECK(line[0]->id == "might");
    CHECK(line[1]->id == "knight");
    CHECK(db.lineage("fighter", "might").size() == 1);
    CHECK(db.lineage("fighter", "").empty());
    CHECK(db.lineage("mage", "knight").empty());
    CHECK(db.lineage("fighter", "berserker").empty());

    // Stats and abilities add up the whole line, with the kit's.
    CHECK(db.classStats("fighter", "knight", 4).at("damage") == doctest::Approx(7));
    CHECK(db.classStats("fighter", "ranger", 5).at("damage") == doctest::Approx(1 + 8 + 4));
    CHECK(knows(db, "fighter", "knight", 4, "a2"));
    CHECK(knows(db, "fighter", "knight", 4, "a3"));
    CHECK_FALSE(knows(db, "fighter", "ranger", 4, "a4"));
    CHECK(knows(db, "fighter", "ranger", 5, "a4"));

    // The next choice: tier 2 from spec_level, tier 3 from spec2_level, none past the last.
    CHECK(db.nextChoiceTier("fighter", "", 1) == 0);
    CHECK(db.nextChoiceTier("fighter", "", 2) == 2);
    CHECK(db.nextChoiceTier("fighter", "might", 3) == 0);
    CHECK(db.nextChoiceTier("fighter", "might", 4) == 3);
    CHECK(db.nextChoiceTier("fighter", "knight", 6) == 0);
    CHECK(db.nextChoiceTier("", "", 6) == 0);

    auto bad = [](const char* json)
    {
        std::vector<std::string> e;
        parseClasses(json, e);
        return !e.empty();
    };
    const char* prog = R"("progression": { "level_cap": 6, "spec_level": 2, "spec2_level": 4, "xp_to_next": [1, 2, 3, 4, 5] })";
    auto with = [&](const char* classes)
    { return std::string("{") + prog + ", " + classes + "}"; };
    CHECK_FALSE(bad(with(R"("classes": [ { "id": "f" } ])").c_str()));
    CHECK(bad(with(R"("classes": [ { "id": "f" }, { "id": "t", "tier": 2, "parent": "f", "unlock_level": 2 },
        { "id": "s", "tier": 3, "parent": "t", "unlock_level": 3 } ])")
            .c_str())); // tier 3 before spec2_level
    CHECK(bad(with(R"("classes": [ { "id": "f" }, { "id": "s", "tier": 3, "parent": "f", "unlock_level": 4 } ])").c_str())); // skips a tier
    CHECK(bad(with(R"("classes": [ { "id": "f" }, { "id": "t", "tier": 2, "parent": "f", "unlock_level": 2, "kit": "nope" } ])").c_str()));
    CHECK(bad(with(R"("classes": [ { "id": "f", "kit": "k" } ], "kits": [ { "id": "k" } ])").c_str())); // tier 1: no kit
    CHECK(bad(with(R"("classes": [ { "id": "f" } ], "kits": [ { "id": "f" } ])").c_str()));              // same id as a class
    CHECK(bad(with(R"("classes": [ { "id": "f" } ], "kits": [ { "id": "k", "abilities": [ { "level": 1, "ability": "nope" } ] } ])").c_str()));
    CHECK(bad(R"({ "progression": { "level_cap": 6, "spec_level": 4, "spec2_level": 4, "xp_to_next": [1, 2, 3, 4, 5] },
        "classes": [ { "id": "f" }, { "id": "t", "tier": 2, "parent": "f", "unlock_level": 4 },
                     { "id": "s", "tier": 3, "parent": "t", "unlock_level": 4 } ] })")); // spec2_level not above spec_level
}

TEST_CASE("Classes: the shipped tree (Stage 14 milestone 1)")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::string err;
    auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);
    const CombatDatabase& db = content->combat;
    CHECK(db.progression().levelCap == 30);
    CHECK(db.progression().specLevel == 10);
    CHECK(db.progression().spec2Level == 20);

    // The tree in docs/stages/STAGE_14.md: each base class's tier 2 entries, each with its tier 3.
    auto names = [&](std::string_view parent)
    {
        std::vector<std::string> out;
        for (const ClassDef* c : db.specializations(parent)) out.push_back(c->id);
        std::sort(out.begin(), out.end());
        return out;
    };
    using V = std::vector<std::string>;
    CHECK(names("fighter") == V{"fighter_discipline", "fighter_might", "fighter_nature"});
    CHECK(names("mage") == V{"mage_arcana", "mage_discipline", "mage_fire", "mage_frost", "mage_might"});
    CHECK(names("healer") == V{"healer_elements", "healer_light", "healer_nature"});
    CHECK(names("fighter_might") == V{"knight", "mercenary"});
    CHECK(names("fighter_discipline") == V{"monk", "paladin"});
    CHECK(names("fighter_nature") == V{"ranger"});
    CHECK(names("mage_fire") == V{"pyromancer"});
    CHECK(names("mage_frost") == V{"frostweaver"});
    CHECK(names("mage_arcana") == V{"arcanist"});
    CHECK(names("mage_might") == V{"spellsword"});
    CHECK(names("mage_discipline") == V{"arcane_archer"});
    CHECK(names("healer_light") == V{"cleric", "divine_paladin"});
    CHECK(names("healer_nature") == V{"druid", "wild_paladin"});
    CHECK(names("healer_elements") == V{"shaman"});

    // Shared kits: the three Paladins share one, and the Ranger has its own.
    for (const char* id : {"paladin", "divine_paladin", "wild_paladin"}) CHECK(db.cls(id)->kit == "paladin_core");
    CHECK(db.cls("ranger")->kit == "ranger_core");

    // Today's specializations are gone as tier 2 (some names return as tier 3).
    for (const char* id : {"guardian", "berserker", "duelist", "warden"}) CHECK_FALSE(db.cls(id));
    for (const char* id : {"pyromancer", "frostweaver", "arcanist", "cleric", "druid"}) CHECK(db.cls(id)->tier == 3);

    // Abilities kept where they fit: Whirlwind for the Mercenary, Taunt for the Knight.
    CHECK(knows(db, "fighter", "mercenary", 20, "whirlwind"));
    CHECK(knows(db, "fighter", "knight", 20, "taunt"));
    CHECK_FALSE(knows(db, "fighter", "fighter_might", 19, "taunt"));
    CHECK(knows(db, "mage", "mage_fire", 10, "ignite"));
}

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

    Harness(u16 port, std::filesystem::path dataDir)
    {
        REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
        std::string err;
        content = loadGameContent(assets.vfs, &err);
        REQUIRE_MESSAGE(content, err);
        sim::GameServerConfig cfg;
        cfg.host.port = port;
        cfg.host.bindLoopbackOnly = true;
        cfg.host.contentHash = content->contentHash;
        cfg.host.tickRate = 20;
        cfg.devCommands = false;
        cfg.allowDebugSpawn = true; // the Guildmaster in the talent test
        cfg.dataDir = dataDir;
        cfg.vfs = &assets.vfs;
        server = std::make_unique<sim::GameServer>(*content, 1337, jobs, cfg);
        REQUIRE(server->start());
    }
    sim::BotClient& addBot(const char* name, u16 port)
    {
        sim::BotConfig b;
        b.port = port;
        b.name = name;
        b.contentHash = content->contentHash;
        b.streamRadius = 2;
        b.stationary = true;
        b.spawn = {0.5f, 0.5f};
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
};

} // namespace

TEST_CASE("Classes: a save with a specialization that's gone chooses again (Stage 14 milestone 1, ENet)")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_classes_old";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir);
    {
        // A Stage 13 Guardian at level 12 with Taunt on its bar.
        persist::Database db;
        REQUIRE(db.open(dir / "game.db"));
        REQUIRE(persist::store::migrate(db));
        REQUIRE(persist::store::upsertAccount(db, persist::AccountRecord{"oldguard", "OldGuard", {}, {}, 0, 0})); // unclaimed
        persist::CharacterRecord c;
        c.cls = "fighter";
        c.spec = "guardian";
        c.level = 12;
        ActionBar bar{};
        bar[2] = {BarKind::Ability, "taunt"};
        bar[3] = {BarKind::Ability, "cleave"};
        c.actionBar = actionBarToJson(bar);
        std::vector<persist::store::SaveRow> rows{{"oldguard", c, true}};
        REQUIRE(persist::store::saveCharacters(db, rows));
    }
    Harness h(27347, dir);
    auto& b = h.addBot("OldGuard", 27347);
    REQUIRE(h.pumpUntil(10.0, [&]
    { return b.character().has_value() && b.actionBar().has_value(); }));
    CHECK(b.character()->cls == ItemDatabase::hashId("fighter"));
    CHECK(b.character()->level == 12);
    CHECK(b.character()->spec == 0u);                                  // Guardian is gone
    CHECK((b.character()->flags & net::kCharCanSpecialize) != 0);      // so it chooses a path again
    const auto& known = b.character()->abilities;
    CHECK(std::find(known.begin(), known.end(), ItemDatabase::hashId("taunt")) == known.end());
    CHECK(std::find(known.begin(), known.end(), ItemDatabase::hashId("cleave")) != known.end());
    const ActionBar& bar = *b.actionBar();
    CHECK(bar[2].kind == BarKind::Empty);                               // Taunt left the bar
    CHECK(bar[3] == BarSlot{BarKind::Ability, "cleave"});

    // Without Dev commands: a path once, then a specialization under it at 20 only.
    auto act = [&](std::vector<std::string> strs)
    {
        const u32 id = b.sendAction(net::ActionKind::ChooseSpec, {}, std::move(strs));
        REQUIRE(h.pumpUntil(5.0, [&]
        { return b.result(id).has_value(); }));
        return b.result(id)->ok;
    };
    CHECK(act({"fighter_might"}));
    CHECK_FALSE(act({"fighter_nature"})); // already chose
    CHECK_FALSE(act({"knight"}));         // level 12
    for (auto& bot : h.bots) bot->stop();
    h.pumpUntil(0.3, []
    { return false; });
    h.server->shutdown();
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Talents: points, rows, ranks, exclusive branches and what they do (Stage 14 milestone 2)")
{
    std::vector<std::string> errors;
    const auto db = parseClasses(R"({
        "progression": { "level_cap": 12, "spec_level": 2, "spec2_level": 4, "talent_from": 3, "talent_every": 2, "talent_row_points": 2,
                         "xp_to_next": [1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1] },
        "classes": [
          { "id": "mage", "tier": 1 },
          { "id": "fire", "tier": 2, "parent": "mage", "unlock_level": 2 },
          { "id": "frost", "tier": 2, "parent": "mage", "unlock_level": 2 }
        ],
        "abilities": [ { "id": "bolt", "kind": "self", "cost": 10, "cooldown": 4 }, { "id": "nova", "kind": "self" } ],
        "talent_trees": [ { "class": "fire", "branches": [
          { "id": "heat", "name": "Heat", "talents": [
            { "id": "t_power", "row": 1, "ranks": 2, "stats": { "spell_power": 3 } },
            { "id": "t_bolt", "row": 2, "ranks": 2, "ability": "bolt", "cost": -0.25, "cooldown": -0.25, "power": 0.1 } ] },
          { "id": "ice", "name": "Ice", "exclusive": "second", "talents": [ { "id": "t_nova", "row": 1, "grants": "nova" } ] },
          { "id": "arcane", "name": "Arcane", "exclusive": "second", "talents": [ { "id": "t_arc", "row": 1, "stats": { "max_mana": 10 } } ] } ] } ]
    })",
        errors);
    REQUIRE_MESSAGE(errors.empty(), (errors.empty() ? std::string() : errors.front()));
    const auto& prog = db.progression();
    CHECK(prog.talentPoints(2) == 0);
    CHECK(prog.talentPoints(3) == 1);
    CHECK(prog.talentPoints(4) == 1);
    CHECK(prog.talentPoints(5) == 2);
    CHECK(prog.talentPoints(11) == 5);
    REQUIRE(db.talentTree("fire"));
    CHECK_FALSE(db.talentTree("frost"));
    CHECK(db.talent("t_bolt").branch->id == "heat");

    TalentRanks t;
    CHECK(db.talentBlocker("fire", t, 2, "t_power") == "Talents start at level 3");
    CHECK(db.talentBlocker("frost", t, 11, "t_power") == "That isn't one of your talents");
    CHECK(db.talentBlocker("fire", t, 11, "nope") == "Unknown talent");
    CHECK(db.talentBlocker("fire", t, 11, "t_bolt") == "Spend 2 points in Heat first");
    CHECK(db.talentBlocker("fire", t, 3, "t_power").empty());
    t["t_power"] = 1;
    CHECK(db.talentBlocker("fire", t, 3, "t_power") == "No talent points left");
    t["t_power"] = 2;
    CHECK(db.talentBlocker("fire", t, 11, "t_power") == "t_power is at its top rank");
    CHECK(db.talentBlocker("fire", t, 11, "t_bolt").empty());
    t["t_bolt"] = 2;
    t["t_nova"] = 1;
    CHECK(db.talentBlocker("fire", t, 11, "t_arc") == "No talent points left"); // 5 of 5
    t["t_power"] = 1;
    CHECK(db.talentBlocker("fire", t, 11, "t_arc") == "You chose Ice: only one of these");
    t["t_power"] = 2;
    CHECK(CombatDatabase::talentSpent(t) == 5);

    // Effects: stats per rank, the ability's multipliers, granted abilities.
    CHECK(db.talentStats(t).at("spell_power") == doctest::Approx(6));
    const AbilityTalentMod m = db.talentMod(t, "bolt");
    CHECK(m.cost == doctest::Approx(0.5));
    CHECK(m.cooldown == doctest::Approx(0.5));
    CHECK(m.power == doctest::Approx(1.2));
    CHECK(db.talentMod(t, "nova").cost == doctest::Approx(1.0));
    REQUIRE(db.talentGrants(t).size() == 1);
    CHECK(db.talentGrants(t).front()->id == "nova");

    // Stale sets: kept when they still fit, emptied when not (fewer points, another tree, too many ranks).
    CHECK(db.validTalents("fire", t, 11) == t);
    CHECK(db.validTalents("fire", t, 9).empty());   // 4 points for 5 spent
    CHECK(db.validTalents("frost", t, 11).empty());
    CHECK(db.validTalents("fire", TalentRanks{{"t_power", 3}}, 11).empty());
    CHECK(db.validTalents("fire", TalentRanks{{"gone", 1}}, 11).empty());
    CHECK(db.validTalents("fire", TalentRanks{{"t_bolt", 1}}, 11).empty()); // row 2 without row 1

    auto bad = [](const char* trees)
    {
        std::vector<std::string> e;
        parseClasses((std::string(R"({ "progression": { "level_cap": 3, "spec_level": 2, "talent_from": 2, "xp_to_next": [1, 1] }, "classes": [ { "id": "m" }, { "id": "f", "tier": 2, "parent": "m", "unlock_level": 2 } ],
            "abilities": [ { "id": "bolt", "kind": "self" } ], "talent_trees": )") +
                         trees + "}")
                         .c_str(),
            e);
        return !e.empty();
    };
    CHECK_FALSE(bad(R"([ { "class": "f", "branches": [ { "id": "b", "talents": [ { "id": "x" } ] } ] } ])"));
    CHECK(bad(R"([ { "class": "m", "branches": [ { "id": "b", "talents": [ { "id": "x" } ] } ] } ])"));       // tier 1
    CHECK(bad(R"([ { "class": "nope", "branches": [ { "id": "b", "talents": [ { "id": "x" } ] } ] } ])"));
    CHECK(bad(R"([ { "class": "f", "branches": [] } ])"));
    CHECK(bad(R"([ { "class": "f", "branches": [ { "id": "b", "talents": [ { "id": "x", "row": 6 } ] } ] } ])"));
    CHECK(bad(R"([ { "class": "f", "branches": [ { "id": "b", "talents": [ { "id": "x", "ranks": 4 } ] } ] } ])"));
    CHECK(bad(R"([ { "class": "f", "branches": [ { "id": "b", "talents": [ { "id": "x", "ability": "nope" } ] } ] } ])"));
    CHECK(bad(R"([ { "class": "f", "branches": [ { "id": "b", "talents": [ { "id": "x", "cost": -0.2 } ] } ] } ])")); // no ability
    CHECK(bad(R"([ { "class": "f", "branches": [ { "id": "b", "talents": [ { "id": "x", "ability": "bolt", "power": 3 } ] } ] } ])"));
    CHECK(bad(R"([ { "class": "f", "branches": [ { "id": "b", "talents": [ { "id": "x", "grants": "nope" } ] } ] } ])"));
    CHECK(bad(R"([ { "class": "f", "branches": [ { "id": "b", "talents": [ { "id": "bolt" } ] } ] } ])"));       // an ability's id
    CHECK(bad(R"([ { "class": "f", "branches": [ { "id": "b", "talents": [ { "id": "x" }, { "id": "x" } ] } ] } ])"));
    // Rows must be reachable: row 2 needs 2 points (the default), which one rank below can't give.
    CHECK(bad(R"([ { "class": "f", "branches": [ { "id": "b", "talents": [ { "id": "x" }, { "id": "y", "row": 2 } ] } ] } ])"));
    CHECK_FALSE(bad(R"([ { "class": "f", "branches": [ { "id": "b", "talents": [ { "id": "x", "ranks": 2 }, { "id": "y", "row": 2 } ] } ] } ])"));
    CHECK(bad(R"([ { "class": "f", "branches": [ { "id": "b", "talents": [ { "id": "x" } ] } ] },
                   { "class": "f", "branches": [ { "id": "c", "talents": [ { "id": "y" } ] } ] } ])"));              // two trees
}

TEST_CASE("Talents: the shipped settings, Path of Might's tree, reset costs and the wire (Stage 14 milestone 2)")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::string err;
    auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);
    const CombatDatabase& db = content->combat;
    CHECK(db.progression().talentPoints(9) == 0);
    CHECK(db.progression().talentPoints(10) == 1);
    CHECK(db.progression().talentPoints(30) == 21);
    const TalentTree* might = db.talentTree("fighter_might");
    REQUIRE(might);
    CHECK(might->branches.size() == 3);
    for (const auto& b : might->branches)
    {
        CHECK(b.talents.size() == 5);
        for (int row = 1; row <= 5; ++row)
            CHECK(std::count_if(b.talents.begin(), b.talents.end(), [&](const TalentDef& d)
            { return d.row == row; }) == 1);
    }

    // game.json "classes": gold × level, doubling for each reset in the window.
    const auto& rc = content->config.classes;
    CHECK(rc.respecCost(0, 20, 0) == 100u);
    CHECK(rc.respecCost(1, 20, 0) == 400u);
    CHECK(rc.respecCost(2, 30, 0) == 1200u);
    CHECK(rc.respecCost(0, 20, 2) == 400u);
    CHECK(parseGameConfig(R"({"classes":{"respec_talents":7}})")->classes.respecTalents == 7u);
    CHECK_FALSE(parseGameConfig(R"({"classes":{"respec_all":-1}})"));
    CHECK_FALSE(parseGameConfig(R"({"classes":5})"));

    // CharacterState carries the talents and resets (v21).
    net::CharacterState s;
    s.cls = 1;
    s.level = 20;
    s.flags = net::kCharCanRespec;
    s.talents = {{ItemDatabase::hashId("might_hardy"), 3}, {7, 1}};
    s.respecs = 2;
    const auto back = net::decodeCharacterState(net::encode(s));
    REQUIRE(back);
    REQUIRE(back->talents.size() == 2);
    CHECK(back->talents[0].talent == ItemDatabase::hashId("might_hardy"));
    CHECK(back->talents[0].rank == 3);
    CHECK(back->respecs == 2);
    CHECK(back->flags == net::kCharCanRespec);
}

TEST_CASE("Talents over the network: learning, the Guildmaster's resets, doubling costs and a restart (Stage 14 milestone 2, ENet)")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_talents";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir);
    {
        // A level 20 Fighter on the Path of Might, with 4 talent points spent (an older save would
        // have none: this one is written as v17 does).
        persist::Database db;
        REQUIRE(db.open(dir / "game.db"));
        REQUIRE(persist::store::migrate(db));
        REQUIRE(persist::store::upsertAccount(db, persist::AccountRecord{"ada", "Ada", {}, {}, 0, 0}));
        persist::CharacterRecord c;
        c.cls = "fighter";
        c.spec = "fighter_might";
        c.level = 20;
        c.gold = 10000;
        c.talentsJson = R"({"t": {"might_thick_skin": 3, "might_heavy_hands": 1}})";
        std::vector<persist::store::SaveRow> rows{{"ada", c, true}};
        REQUIRE(persist::store::saveCharacters(db, rows));
    }
    auto talentsOf = [](const sim::BotClient& b)
    {
        std::map<u32, int> out;
        for (const auto& t : b.character()->talents) out[t.talent] = t.rank;
        return out;
    };
    const u32 thickSkin = ItemDatabase::hashId("might_thick_skin"), heavyHands = ItemDatabase::hashId("might_heavy_hands");
    {
        Harness h(27348, dir);
        auto& b = h.addBot("Ada", 27348);
        REQUIRE(h.pumpUntil(10.0, [&]
        { return b.character().has_value() && b.gold() == 10000; }));
        CHECK(talentsOf(b) == std::map<u32, int>{{thickSkin, 3}, {heavyHands, 1}});
        CHECK((b.character()->flags & net::kCharCanRespec) == 0);
        auto act = [&](net::ActionKind k, std::vector<i32> ints, std::vector<std::string> strs = {})
        {
            const u32 id = b.sendAction(k, std::move(ints), std::move(strs));
            REQUIRE(h.pumpUntil(5.0, [&]
            { return b.result(id).has_value(); }));
            h.pumpUntil(0.15, []
            { return false; });
            return *b.result(id);
        };
        auto armor = [&]
        { return h.server->combatantOf(b.entityId())->stats.at("armor"); };
        const double armorWith = armor();

        // Learning: rows open with points in the branch; ranks stop at the top.
        CHECK(act(net::ActionKind::TalentLearn, {}, {"might_cleaving_blows"}).message == "Spend 2 points in Brawn first");
        CHECK(act(net::ActionKind::TalentLearn, {}, {"might_heavy_hands"}).message == "Heavy Hands (rank 2 of 3)");
        CHECK(act(net::ActionKind::TalentLearn, {}, {"might_heavy_hands"}).ok);
        CHECK(act(net::ActionKind::TalentLearn, {}, {"might_heavy_hands"}).message == "Heavy Hands is at its top rank");
        CHECK(act(net::ActionKind::TalentLearn, {}, {"might_cleaving_blows"}).ok);
        CHECK(act(net::ActionKind::TalentLearn, {}, {"pyro_nothing"}).message == "Unknown talent");
        REQUIRE(h.pumpUntil(2.0, [&]
        { return talentsOf(b).size() == 3; }));

        // Resets need the Guildmaster (this server has no Dev commands).
        CHECK(act(net::ActionKind::TalentReset, {0, 100}).message == "Ask a Guildmaster to reset your training");
        const glm::vec3 me = h.server->combatantOf(b.entityId())->position;
        const net::NetId gm = h.server->spawnCreature("guildmaster_npc", me + glm::vec3(2.0f, 0.0f, 2.0f));
        REQUIRE(gm);
        const i32 gmi = static_cast<i32>(gm);
        auto choose = [&](const char* text)
        {
            REQUIRE(h.pumpUntil(3.0, [&]
            { return b.dialogue().has_value(); }));
            for (const auto& c : b.dialogue()->choices)
                if (c.text == text)
                {
                    const auto r = act(net::ActionKind::DialogueChoose, {gmi, c.index});
                    REQUIRE_MESSAGE(r.ok, r.message);
                    return;
                }
            FAIL("no answer '" << text << "'");
        };
        REQUIRE(act(net::ActionKind::Talk, {gmi}).ok);
        choose("I'd like to rethink my training.");
        REQUIRE(h.pumpUntil(3.0, [&]
        { return b.dialogue().has_value() && b.dialogue()->text.find("for a fee") != std::string::npos; }));
        choose("Show me my training.");
        REQUIRE(h.pumpUntil(3.0, [&]
        { return (b.character()->flags & net::kCharCanRespec) != 0; }));

        // Talents only: 5 gold a level; the next within a day costs twice as much.
        CHECK(act(net::ActionKind::TalentReset, {0, 100}).message == "Your talents are reset for 100 gold");
        REQUIRE(h.pumpUntil(2.0, [&]
        { return b.character()->talents.empty() && b.gold() == 9900; }));
        CHECK(armor() == doctest::Approx(armorWith - 9.0)); // Thick Skin's 3 ranks of +3 armour are gone
        CHECK(b.character()->respecs == 1);
        CHECK(act(net::ActionKind::TalentReset, {0, 200}).message == "You have no talents to reset");
        CHECK(act(net::ActionKind::TalentReset, {1, 800}).message == "You haven't chosen a specialization");
        REQUIRE(act(net::ActionKind::TalentLearn, {}, {"might_hardy"}).message == "Spend 4 points in Iron first");
        REQUIRE(act(net::ActionKind::TalentLearn, {}, {"might_thick_skin"}).ok);
        CHECK(act(net::ActionKind::TalentReset, {0, 100}).message == "It costs 200 gold now");
        CHECK(act(net::ActionKind::TalentReset, {0, 200}).ok);

        // Everything from the path: 40 gold a level, doubled twice.
        CHECK(act(net::ActionKind::TalentReset, {2, 3200}).message == "Your path, specialization and talents are reset for 3200 gold");
        REQUIRE(h.pumpUntil(2.0, [&]
        { return b.character()->spec == 0u && (b.character()->flags & net::kCharCanSpecialize); }));
        CHECK(b.gold() == 9900 - 200 - 3200);
        CHECK(act(net::ActionKind::ChooseSpec, {}, {"fighter_might"}).ok);
        CHECK(act(net::ActionKind::TalentLearn, {}, {"might_second_breath"}).ok);

        // Walking away ends the offer.
        h.server->debugTeleport(b.entityId(), me + glm::vec3(30.0f, 0.0f, 0.0f));
        REQUIRE(h.pumpUntil(5.0, [&]
        { return (b.character()->flags & net::kCharCanRespec) == 0; }));
        for (auto& bot : h.bots) bot->stop();
        h.pumpUntil(0.3, []
        { return false; });
        h.server->shutdown();
    }
    {
        // After a restart: the talent, the path and the resets in the window are as they were.
        Harness h(27348, dir);
        auto& b = h.addBot("Ada", 27348);
        REQUIRE(h.pumpUntil(10.0, [&]
        { return b.character().has_value() && b.gold() > 0; }));
        CHECK(b.character()->spec == ItemDatabase::hashId("fighter_might"));
        CHECK(talentsOf(b) == std::map<u32, int>{{ItemDatabase::hashId("might_second_breath"), 1}});
        CHECK(b.character()->respecs == 3);
        CHECK(b.gold() == 6500);
        for (auto& bot : h.bots) bot->stop();
        h.pumpUntil(0.3, []
        { return false; });
        h.server->shutdown();
    }
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Rogue: the class, daggers, Hide's data and its checks (Stage 14 milestone 3)")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::string err;
    auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);
    const CombatDatabase& db = content->combat;

    // The fourth base class: stamina, abilities at 1-8.
    const ClassDef* rogue = db.cls("rogue");
    REQUIRE(rogue);
    CHECK(rogue->tier == 1);
    CHECK(rogue->resource == ResourceKind::Stamina);
    CHECK(knows(db, "rogue", "", 1, "stab"));
    CHECK_FALSE(knows(db, "rogue", "", 1, "backstab"));
    CHECK(knows(db, "rogue", "", 2, "backstab"));
    CHECK(knows(db, "rogue", "", 3, "poison_blade"));
    CHECK(knows(db, "rogue", "", 4, "hide"));
    CHECK(knows(db, "rogue", "", 6, "evade"));
    CHECK(knows(db, "rogue", "", 8, "smoke_bomb"));
    for (const char* id : {"stab", "backstab", "poison_blade"}) CHECK(db.ability(id)->weapon == "melee"); // fists too, like the Fighter

    // Hidden: a stealth status that slows you; Hide applies it; guards and wolves are alert.
    const StatusDef* hidden = db.status("hidden");
    REQUIRE(hidden);
    CHECK(hidden->hidden);
    CHECK_FALSE(hidden->harmful);
    CHECK(hidden->percent.at("move_speed") == doctest::Approx(-0.3));
    CHECK(db.ability("hide")->selfStatuses == std::vector<std::string>{"hidden"});
    CHECK(db.ability("hide")->cooldown == doctest::Approx(10.0));
    CHECK(db.status("evading")->invulnerable);
    CHECK(db.status("poisoned")->maxStacks == 5);
    CHECK(db.creature("town_guard")->alert);
    CHECK(db.creature("wolf")->alert);
    CHECK_FALSE(db.creature("brute")->alert);
    StatusSet set;
    CHECK_FALSE(set.hidden());
    set.apply(*hidden, 1, 0.0, 1);
    CHECK(set.hidden());

    // Bad data: a hidden status must be a helpful one; an ability may need a dagger.
    {
        std::vector<std::string> e;
        parseClasses(R"({"statuses": [ { "id": "veil", "name": "Veil", "hidden": true } ]})", e);
        CHECK(std::any_of(e.begin(), e.end(), [](const std::string& s)
        { return s.find("hidden must not be harmful") != std::string::npos; }));
        e.clear();
        parseClasses(R"({"abilities": [ { "id": "shiv", "kind": "melee_arc", "weapon": "dagger" }, { "id": "zap", "kind": "melee_arc", "weapon": "wand" } ]})", e);
        CHECK(e.size() == 1);
        CHECK(std::any_of(e.begin(), e.end(), [](const std::string& s)
        { return s.find("ability zap: weapon must be melee, dagger") != std::string::npos; }));
    }

    // Daggers: a one-hand weapon that swings faster for less than a sword, and counts as melee.
    const ItemDatabase& items = content->items;
    const GearDef* dagger = items.gear("dagger");
    REQUIRE(dagger);
    CHECK(dagger->weapon == "dagger");
    CHECK(dagger->slot == EquipSlot::Weapon);
    const GearInstance d{1, "dagger", {{"blade", "dagger_blade", "iron"}, {"hilt", "hilt", "oak"}}};
    const GearInstance s{2, "sword", {{"blade", "blade", "iron"}, {"hilt", "hilt", "oak"}, {"guard", "guard", "iron"}}};
    const StatMap ds = gearStats(d, items), ss = gearStats(s, items);
    CHECK(ds.at("damage") < ss.at("damage"));
    CHECK(ds.at("attack_speed") > ss.at("attack_speed"));
    Inventory inv;
    inv.set(kEquipBase + 0, d);
    CHECK(hasWeaponFor(inv, items, "melee"));
    CHECK(hasWeaponFor(inv, items, "dagger"));
    CHECK_FALSE(hasWeaponFor(inv, items, "bow"));
    CHECK(std::string(basicAttackFor(inv, items)) == "strike");
    inv.set(kEquipBase + 0, s);
    CHECK_FALSE(hasWeaponFor(inv, items, "dagger"));
}

TEST_CASE("Rogue: hidden players leave others' views beyond 8 m, but not their party's (Stage 14 milestone 3)")
{
    sim::ReplicationConfig cfg;
    const net::NetId viewer = 1, rogue = 2, bystander = 3;
    std::unordered_map<net::NetId, sim::ReplicatedEntity> entities;
    auto place = [&](net::NetId id, glm::vec3 at, bool hidden, u32 party)
    {
        sim::ReplicatedEntity e{id, at, 0.0f, 0, "e", 0xFFFFFFFFu, nullptr};
        e.hidden = hidden;
        e.party = party;
        entities[id] = e;
    };
    auto update = [&](sim::ClientView& v, u32 party)
    {
        sim::SpatialGrid grid(cfg.cellSize);
        for (const auto& [id, e] : entities) grid.insert(id, e.position);
        net::Snapshot head;
        head.selfPosition = entities.at(viewer).position;
        v.setParty(party);
        return v.update(entities, grid, head, 1.0, cfg);
    };
    place(viewer, {0, 0, 0}, false, 0);
    place(rogue, {20, 0, 0}, false, 0);
    place(bystander, {30, 0, 0}, false, 0);
    sim::ClientView v(1, viewer);
    auto out = update(v, 0);
    CHECK(v.knows(rogue));
    CHECK(std::find(out.spawned.begin(), out.spawned.end(), rogue) != out.spawned.end()); // its statuses follow the spawn

    // Hidden at 20 m: gone. At 8 m (and nearer): back. Its party sees it anywhere in range.
    place(rogue, {20, 0, 0}, true, 7);
    update(v, 0);
    CHECK_FALSE(v.knows(rogue));
    CHECK(v.knows(bystander));
    place(rogue, {8, 0, 0}, true, 7);
    out = update(v, 0);
    CHECK(v.knows(rogue));
    CHECK(out.spawned == std::vector<net::NetId>{rogue});
    place(rogue, {9, 0, 0}, true, 7);
    update(v, 0);
    CHECK_FALSE(v.knows(rogue));
    update(v, 7); // the viewer joins its party
    CHECK(v.knows(rogue));
    place(rogue, {60, 0, 0}, true, 7);
    update(v, 7);
    CHECK(v.knows(rogue));
    update(v, 0); // and leaves
    CHECK_FALSE(v.knows(rogue));
    place(rogue, {60, 0, 0}, false, 7); // seen again
    update(v, 0);
    CHECK(v.knows(rogue));
}

TEST_CASE("Fighter: the base kit, three Paths, five specializations and their trees (Stage 14 milestone 4)")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::string err;
    auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);
    const CombatDatabase& db = content->combat;
    auto levelsOf = [&](const ClassDef* c)
    {
        std::vector<int> out;
        for (const auto& g : c->abilities) out.push_back(g.level);
        std::sort(out.begin(), out.end());
        return out;
    };
    using L = std::vector<int>;

    // The base kit: six abilities from 1 to 8, Hamstring new at 3.
    CHECK(levelsOf(db.cls("fighter")) == L{1, 2, 3, 4, 6, 8});
    CHECK(knows(db, "fighter", "", 3, "hamstring"));

    // Each Path grants two abilities, at 10 and 14, and owns a tree of three branches of five.
    std::vector<std::string> lineAbilities{"strike", "shoot"}; // everything a Fighter can use, for the trees
    for (const ClassDef* path : db.specializations("fighter"))
    {
        INFO(path->id);
        CHECK(levelsOf(path) == L{10, 14});
        const TalentTree* tree = db.talentTree(path->id);
        REQUIRE(tree);
        CHECK(tree->branches.size() == 3);
        for (const auto& b : tree->branches)
        {
            CHECK(b.talents.size() == 5);
            for (int row = 1; row <= 5; ++row)
                CHECK(std::count_if(b.talents.begin(), b.talents.end(), [&](const TalentDef& d)
                { return d.row == row; }) == 1);
        }
        // Every specialization grants 20 and 24, from itself or its shared kit; a shared one adds
        // its own third at 28.
        for (const ClassDef* spec : db.specializations(path->id))
        {
            INFO(spec->id);
            L levels = levelsOf(spec);
            if (!spec->kit.empty())
            {
                for (int l : levelsOf(db.kit(spec->kit))) levels.push_back(l);
                std::sort(levels.begin(), levels.end());
            }
            CHECK(levels == (spec->kit.empty() ? L{20, 24} : L{20, 24, 28}));
            for (const AbilityDef* a : db.knownAbilities("fighter", spec->id, 30)) lineAbilities.push_back(a->id);
        }
    }
    // A talent changes only abilities a Fighter can have.
    for (const ClassDef* path : db.specializations("fighter"))
        for (const auto& b : db.talentTree(path->id)->branches)
            for (const auto& t : b.talents)
                if (!t.ability.empty())
                {
                    INFO(t.id << " changes " << t.ability);
                    CHECK(std::find(lineAbilities.begin(), lineAbilities.end(), t.ability) != lineAbilities.end());
                }

    // The shared cores: every Paladin lays on hands and consecrates; the Fighter's adds Judgement.
    CHECK(knows(db, "fighter", "paladin", 20, "lay_on_hands"));
    CHECK(knows(db, "fighter", "paladin", 24, "consecration"));
    CHECK_FALSE(knows(db, "fighter", "paladin", 27, "judgement"));
    CHECK(knows(db, "fighter", "paladin", 28, "judgement"));
    CHECK(knows(db, "healer", "wild_paladin", 20, "lay_on_hands"));
    CHECK_FALSE(knows(db, "healer", "wild_paladin", 30, "judgement"));
    CHECK(knows(db, "fighter", "ranger", 24, "hunters_mark"));
    CHECK(knows(db, "fighter", "ranger", 28, "pinning_shot"));
    CHECK(db.ability("aimed_shot")->weapon == "bow");
    // Kit abilities cost no stamina or mana, so they fit every class that shares them...
    for (const char* id : {"lay_on_hands", "consecration", "hunters_mark"}) CHECK(db.ability(id)->resource == ResourceKind::None);
    // ...except the Ranger's Aimed Shot: Fighters and Rogues both run on stamina.
    CHECK(db.ability("aimed_shot")->resource == ResourceKind::Stamina);

    // The kept abilities stay where milestone 1 put them, and the Paths' new ones are theirs.
    CHECK(knows(db, "fighter", "fighter_might", 14, "execute"));
    CHECK_FALSE(knows(db, "fighter", "fighter_discipline", 30, "execute"));
    CHECK(knows(db, "fighter", "monk", 24, "inner_calm"));
    CHECK(knows(db, "fighter", "knight", 24, "shield_wall"));
    CHECK(db.status("sundered")->maxStacks == 3);
    CHECK(db.status("marked")->harmful);
}

TEST_CASE("Mage: the base kit, three Schools, two Paths, five specializations, their trees and the second school (Stage 14 milestone 5)")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::string err;
    auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);
    const CombatDatabase& db = content->combat;
    auto levelsOf = [&](const ClassDef* c)
    {
        std::vector<int> out;
        for (const auto& g : c->abilities) out.push_back(g.level);
        std::sort(out.begin(), out.end());
        return out;
    };
    using L = std::vector<int>;
    CHECK(levelsOf(db.cls("mage")) == L{1, 2, 3, 4, 6, 8});
    CHECK(db.progression().talentRowPoints == 2);

    std::vector<std::string> lineAbilities{"strike", "shoot", "bolt"};
    const std::vector<std::string> lesser{"scorch", "fire_ward", "frost_snap", "frost_armor", "arcane_spark", "mana_surge"};
    for (const ClassDef* path : db.specializations("mage"))
    {
        INFO(path->id);
        CHECK(levelsOf(path) == L{10, 14});
        for (const ClassDef* spec : db.specializations(path->id))
        {
            INFO(spec->id);
            CHECK(levelsOf(spec) == L{20, 24});
            for (const AbilityDef* a : db.knownAbilities("mage", spec->id, 30)) lineAbilities.push_back(a->id);
        }
        const TalentTree* tree = db.talentTree(path->id);
        REQUIRE(tree);
        // A School's tree: its own three branches and one for each other school, which lock each other.
        const bool school = path->id == "mage_fire" || path->id == "mage_frost" || path->id == "mage_arcana";
        CHECK(tree->branches.size() == (school ? 5u : 3u));
        int seconds = 0;
        for (const auto& b : tree->branches)
        {
            CHECK(b.talents.size() == 5);
            if (!b.exclusive.empty())
            {
                ++seconds;
                CHECK(b.exclusive == "second_school");
                int grants = 0;
                for (const auto& t : b.talents)
                    if (!t.grants.empty())
                    {
                        ++grants;
                        CHECK(std::find(lesser.begin(), lesser.end(), t.grants) != lesser.end());
                    }
                CHECK(grants == 2);
            }
        }
        CHECK(seconds == (school ? 2 : 0));
    }
    // Fire's tree teaches Frost's and Arcana's lesser spells, never its own.
    CHECK(db.talent("fire_frost_lesser1").talent->grants == "frost_snap");
    CHECK(db.talent("fire_arcana_lesser2").talent->grants == "mana_surge");
    CHECK_FALSE(db.talent("fire_fire_lesser1").talent);
    // A talent changes only abilities a Mage can have, its lesser spells included.
    for (const auto& l : lesser) lineAbilities.push_back(l);
    for (const ClassDef* path : db.specializations("mage"))
        for (const auto& b : db.talentTree(path->id)->branches)
            for (const auto& t : b.talents)
                if (!t.ability.empty())
                {
                    INFO(t.id << " changes " << t.ability);
                    CHECK(std::find(lineAbilities.begin(), lineAbilities.end(), t.ability) != lineAbilities.end());
                }

    // The second school: points in Frost lock Arcana; two points open Frost's second row.
    TalentRanks t{{"fire_frost_lesser1", 1}};
    CHECK(db.talentGrants(t).front()->id == "frost_snap");
    CHECK(db.talentBlocker("mage_fire", t, 30, "fire_arcana_lesser1") == "You chose Frost (second school): only one of these");
    CHECK(db.talentBlocker("mage_fire", t, 30, "fire_frost_study") == "Spend 2 points in Frost (second school) first");
    t["fire_frost_lesser1"] = 2;
    CHECK(db.talentBlocker("mage_fire", t, 30, "fire_frost_study").empty());
    // The lesser spells are weaker than the School's own.
    CHECK(db.ability("scorch")->coeff < db.ability("meteor")->coeff);
    CHECK(db.ability("frost_snap")->coeff < db.ability("ice_lance")->coeff);
    CHECK(db.ability("arcane_spark")->coeff < db.ability("arcane_bolt")->coeff);

    // Every shipped branch's rows can be reached (the load check), and the Paths' bows need a bow.
    for (const char* id : {"arcane_shot", "frost_arrow", "starfall_arrows", "seeker_arrow"}) CHECK(db.ability(id)->weapon == "bow");
    CHECK(db.status("ice_block")->invulnerable);
    CHECK(db.status("ice_block")->root);
}

TEST_CASE("Healer: the base kit, three Houses, five specializations and their trees (Stage 14 milestone 6)")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::string err;
    auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);
    const CombatDatabase& db = content->combat;
    auto levelsOf = [&](const ClassDef* c)
    {
        std::vector<int> out;
        for (const auto& g : c->abilities) out.push_back(g.level);
        std::sort(out.begin(), out.end());
        return out;
    };
    using L = std::vector<int>;
    CHECK(levelsOf(db.cls("healer")) == L{1, 1, 2, 3, 4, 6, 8});

    std::vector<std::string> lineAbilities{"strike", "shoot", "bolt"};
    for (const ClassDef* house : db.specializations("healer"))
    {
        INFO(house->id);
        // The House of Nature keeps Sure Grip at 16 (climbing, Stage 9).
        CHECK(levelsOf(house) == (house->id == "healer_nature" ? L{10, 14, 16} : L{10, 14}));
        const TalentTree* tree = db.talentTree(house->id);
        REQUIRE(tree);
        CHECK(tree->branches.size() == 3);
        for (const auto& b : tree->branches) CHECK(b.talents.size() == 5);
        for (const ClassDef* spec : db.specializations(house->id))
        {
            INFO(spec->id);
            L levels = levelsOf(spec);
            if (!spec->kit.empty())
            {
                for (int l : levelsOf(db.kit(spec->kit))) levels.push_back(l);
                std::sort(levels.begin(), levels.end());
            }
            CHECK(levels == (spec->kit.empty() ? L{20, 24} : L{20, 24, 28}));
            for (const AbilityDef* a : db.knownAbilities("healer", spec->id, 30)) lineAbilities.push_back(a->id);
        }
    }
    for (const ClassDef* house : db.specializations("healer"))
        for (const auto& b : db.talentTree(house->id)->branches)
            for (const auto& t : b.talents)
                if (!t.ability.empty())
                {
                    INFO(t.id << " changes " << t.ability);
                    CHECK(std::find(lineAbilities.begin(), lineAbilities.end(), t.ability) != lineAbilities.end());
                }

    // The Paladins: the shared core at 20 and 24, then each base class's own at 28. The Divine
    // Paladin no longer has four abilities at 20-24 (milestone 4's leftover).
    CHECK(knows(db, "healer", "divine_paladin", 20, "lay_on_hands"));
    CHECK_FALSE(knows(db, "healer", "divine_paladin", 27, "spirit_ward"));
    CHECK(knows(db, "healer", "divine_paladin", 28, "spirit_ward"));
    CHECK_FALSE(knows(db, "healer", "divine_paladin", 30, "retribution"));
    CHECK(knows(db, "healer", "wild_paladin", 28, "retribution"));
    CHECK_FALSE(knows(db, "healer", "wild_paladin", 30, "spirit_ward"));
    // Every tier 2 and tier 3 class under the three base classes now grants abilities.
    for (const char* base : {"fighter", "mage", "healer"})
        for (const ClassDef* t2 : db.specializations(base))
        {
            CHECK_MESSAGE(!t2->abilities.empty(), t2->id);
            for (const ClassDef* t3 : db.specializations(t2->id)) CHECK_MESSAGE(!t3->abilities.empty(), t3->id);
        }
}

TEST_CASE("Rogue: three Paths, four specializations and their trees (Stage 14 milestone 7)")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::string err;
    auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);
    const CombatDatabase& db = content->combat;
    auto levelsOf = [&](const ClassDef* c)
    {
        std::vector<int> out;
        for (const auto& g : c->abilities) out.push_back(g.level);
        std::sort(out.begin(), out.end());
        return out;
    };
    using L = std::vector<int>;

    std::vector<std::string> paths;
    for (const ClassDef* p : db.specializations("rogue")) paths.push_back(p->id);
    std::sort(paths.begin(), paths.end());
    CHECK(paths == std::vector<std::string>{"rogue_discipline", "rogue_thieves", "rogue_wilds"});

    std::vector<std::string> lineAbilities{"strike", "shoot", "bolt"};
    for (const ClassDef* path : db.specializations("rogue"))
    {
        INFO(path->id);
        CHECK(levelsOf(path) == L{10, 14});
        const TalentTree* tree = db.talentTree(path->id);
        REQUIRE(tree);
        CHECK(tree->branches.size() == 3);
        for (const auto& b : tree->branches)
        {
            CHECK(b.talents.size() == 5);
            for (int row = 1; row <= 5; ++row)
                CHECK(std::count_if(b.talents.begin(), b.talents.end(), [&](const TalentDef& t)
                { return t.row == row; }) == 1);
        }
        for (const ClassDef* spec : db.specializations(path->id))
        {
            INFO(spec->id);
            L levels = levelsOf(spec);
            if (!spec->kit.empty())
            {
                for (int l : levelsOf(db.kit(spec->kit))) levels.push_back(l);
                std::sort(levels.begin(), levels.end());
            }
            CHECK(levels == (spec->kit.empty() ? L{20, 24} : L{20, 24, 28}));
            for (const AbilityDef* a : db.knownAbilities("rogue", spec->id, 30)) lineAbilities.push_back(a->id);
        }
    }
    // Every talent that changes an ability names one a Rogue can have.
    for (const ClassDef* path : db.specializations("rogue"))
        for (const auto& b : db.talentTree(path->id)->branches)
            for (const auto& t : b.talents)
                if (!t.ability.empty())
                {
                    INFO(t.id << " changes " << t.ability);
                    CHECK(std::find(lineAbilities.begin(), lineAbilities.end(), t.ability) != lineAbilities.end());
                }

    CHECK(knows(db, "rogue", "thief", 20, "fan_of_knives"));
    CHECK(knows(db, "rogue", "thief", 24, "shadowstep"));
    CHECK(knows(db, "rogue", "thief", 24, "garrote"));
    CHECK(knows(db, "rogue", "assassin", 24, "vanish"));
    CHECK_FALSE(knows(db, "rogue", "assassin", 30, "fan_of_knives"));
    CHECK(knows(db, "rogue", "archer", 20, "rain_of_arrows"));
    CHECK(knows(db, "rogue", "archer", 20, "quick_shot"));
    CHECK_FALSE(knows(db, "rogue", "archer", 30, "garrote"));

    // The Rogue's Ranger shares the core with the Fighter's, and has its own at 28.
    const ClassDef* rr = db.cls("rogue_ranger");
    REQUIRE(rr);
    CHECK(rr->kit == db.cls("ranger")->kit);
    CHECK(knows(db, "rogue", "rogue_ranger", 20, "aimed_shot"));
    CHECK(knows(db, "rogue", "rogue_ranger", 24, "hunters_mark"));
    CHECK_FALSE(knows(db, "rogue", "rogue_ranger", 27, "venom_arrow"));
    CHECK(knows(db, "rogue", "rogue_ranger", 28, "venom_arrow"));
    CHECK_FALSE(knows(db, "rogue", "rogue_ranger", 30, "pinning_shot"));
    CHECK_FALSE(knows(db, "fighter", "ranger", 30, "venom_arrow"));
    CHECK(knows(db, "rogue", "rogue_ranger", 20, "snare_trap"));

    // Every tier 2 and tier 3 class of all four base classes now grants abilities.
    for (const char* base : {"fighter", "mage", "healer", "rogue"})
        for (const ClassDef* t2 : db.specializations(base))
        {
            CHECK_MESSAGE(!t2->abilities.empty(), t2->id);
            for (const ClassDef* t3 : db.specializations(t2->id)) CHECK_MESSAGE(!t3->abilities.empty(), t3->id);
        }
}

TEST_CASE("Damage over time: the Paladins' passive, talents and the Fortitude affix (Stage 14 milestone 8)")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::string err;
    auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);
    const CombatDatabase& db = content->combat;
    const ItemDatabase& items = content->items;

    // Every player has the stat, at 0.
    REQUIRE(content->config.playerStats.contains("dot_resist"));
    CHECK(content->config.playerStats.at("dot_resist") == 0.0);

    // The Paladin core gives 0.25, and all three Paladins have the core.
    const ClassDef* core = db.kit("paladin_core");
    REQUIRE(core);
    CHECK(core->baseStats.at("dot_resist") == doctest::Approx(0.25));
    for (const char* p : {"paladin", "divine_paladin", "wild_paladin"})
    {
        INFO(p);
        REQUIRE(db.cls(p));
        CHECK(db.cls(p)->kit == "paladin_core");
    }

    // Talents that give it, in three trees.
    int talents = 0;
    for (const char* tree : {"fighter_might", "healer_light", "rogue_wilds"})
    {
        INFO(tree);
        bool found = false;
        for (const auto& b : db.talentTree(tree)->branches)
            for (const auto& t : b.talents)
                if (t.stats.contains("dot_resist"))
                {
                    found = true;
                    ++talents;
                    CHECK(t.stats.at("dot_resist") > 0.0);
                    CHECK(t.stats.at("dot_resist") * t.ranks <= 0.3);
                }
        CHECK(found);
    }
    CHECK(talents == 3);

    // "of Fortitude": armour only, named after the gear, and it rolls under the Guard focus.
    const AffixDef* fort = items.affix("fortitude");
    REQUIRE(fort);
    CHECK(fort->name == "of Fortitude");
    CHECK(fort->flat.at("dot_resist") == doctest::Approx(0.1));
    CHECK(std::find(fort->slots.begin(), fort->slots.end(), EquipSlot::Weapon) == fort->slots.end());
    CHECK(std::find(fort->slots.begin(), fort->slots.end(), EquipSlot::Chest) != fort->slots.end());
    CHECK(affixTouches(*fort, GearFocus::Guard));
    GearInstance helm{1, "helm", {}};
    helm.affixes = {"fortitude", "stalwart"};
    const std::string name = gearName(helm, items);
    INFO(name);
    CHECK(name.starts_with("Stalwart Helm"));
    CHECK(name.ends_with("of Fortitude"));
    CHECK(gearStats(helm, items).at("dot_resist") == doctest::Approx(0.1));
}

TEST_CASE("Keystones: talent scripts parse, and Cutthroat and Saintly change real hits over the network (Stage 14 milestone 11, ENet)")
{
    // A talent's script must be a Lua module under assets:/scripts/.
    {
        CombatDatabase db;
        std::vector<std::string> errors;
        db.parse(R"({"talent_trees": [{"class": "fighter_might", "branches": [{"id": "b", "name": "B", "talents": [
            {"id": "k1", "name": "K1", "row": 1, "ranks": 1, "description": "", "script": "assets:/scripts/talents/unbound.lua"},
            {"id": "k2", "name": "K2", "row": 1, "ranks": 1, "description": "", "script": "talents/unbound.lua"},
            {"id": "k3", "name": "K3", "row": 1, "ranks": 1, "description": "", "script": "assets:/scripts/talents/unbound.txt"}]}]}]})",
            "test", errors);
        const auto* tree = db.talentTree("fighter_might");
        REQUIRE(tree);
        CHECK(tree->branches.front().talents.front().script == "assets:/scripts/talents/unbound.lua");
        db.validate(nullptr, errors);
        int bad = 0;
        for (const auto& e : errors)
            if (e.find("script must be an assets:/scripts/") != std::string::npos) ++bad;
        CHECK(bad == 2);
    }

    const auto dir = std::filesystem::temp_directory_path() / "bq_test_keystones";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir);
    {
        // A Thieves Guild Rogue with Cutthroat, and a House of Light Healer with Saintly.
        persist::Database db;
        REQUIRE(db.open(dir / "game.db"));
        REQUIRE(persist::store::migrate(db));
        REQUIRE(persist::store::upsertAccount(db, persist::AccountRecord{"ada", "Ada", {}, {}, 0, 0}));
        REQUIRE(persist::store::upsertAccount(db, persist::AccountRecord{"bea", "Bea", {}, {}, 0, 0}));
        persist::CharacterRecord a;
        a.cls = "rogue";
        a.spec = "rogue_thieves";
        a.level = 20;
        a.talentsJson = R"({"t": {"thieves_keen_edge": 3, "thieves_deep_wire": 2, "thieves_weak_spot": 2, "thieves_open_vein": 2, "thieves_cutthroat": 1}})";
        persist::CharacterRecord b;
        b.cls = "healer";
        b.spec = "healer_light";
        b.level = 20;
        b.talentsJson = R"({"t": {"light_blessed": 3, "light_swift_heal": 2, "light_radiance": 2, "light_great_prayer": 2, "light_saint": 1}})";
        std::vector<persist::store::SaveRow> rows{{"ada", a, true}, {"bea", b, true}};
        REQUIRE(persist::store::saveCharacters(db, rows));
    }
    {
        Harness h(27356, dir);
        auto& ada = h.addBot("Ada", 27356);
        auto& bea = h.addBot("Bea", 27356);
        REQUIRE(h.pumpUntil(10.0, [&]
        { return ada.character() && ada.entityId() && bea.character() && bea.entityId(); }));
        auto has = [](const sim::BotClient& bot, const char* talent)
        {
            for (const auto& t : bot.character()->talents)
                if (t.talent == ItemDatabase::hashId(talent)) return t.rank > 0;
            return false;
        };
        REQUIRE(has(ada, "thieves_cutthroat"));
        REQUIRE(has(bea, "light_saint"));
        auto act = [&](sim::BotClient& bot, net::ActionKind k, std::vector<i32> ints, std::vector<std::string> strs = {})
        {
            const u32 id = bot.sendAction(k, std::move(ints), std::move(strs));
            REQUIRE(h.pumpUntil(5.0, [&]
            { return bot.result(id).has_value(); }));
            return *bot.result(id);
        };
        CHECK(act(ada, net::ActionKind::DuelRequest, {}, {"Bea"}).ok);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return bea.duel().phase == net::DuelPhase::Incoming; }));
        CHECK(act(bea, net::ActionKind::DuelRespond, {1}).ok);
        REQUIRE(h.pumpUntil(6.0, [&]
        { return ada.duel().phase == net::DuelPhase::Active && bea.duel().phase == net::DuelPhase::Active; }));

        sim::Combatant* ac = h.server->combatantOf(ada.entityId());
        sim::Combatant* bc = h.server->combatantOf(bea.entityId());
        REQUIRE(ac);
        REQUIRE(bc);
        REQUIRE(h.server->scripts());
        // One 30-power physical blow from `src` to `dst` at `health` x its max, through the game's
        // hit path (bq.damage), with no critical: what the target has left after it, x its max.
        auto blow = [&](sim::BotClient& src, sim::Combatant& from, sim::Combatant& to, sim::BotClient& dst, double health)
        {
            from.stats["crit_chance"] = 0.0;
            to.vitals.health = to.vitals.maxHealth * health;
            const auto err = h.server->scripts()->runString(std::format("bq.damage({}, {}, 30, 'physical')", src.entityId(), dst.entityId()), "test");
            CHECK_MESSAGE(!err, err.value_or(""));
            return to.vitals.health / to.vitals.maxHealth;
        };
        const double full = 1.0 - blow(ada, *ac, *bc, bea, 1.0); // the blow, x Bea's max health
        REQUIRE(full > 0.01);
        REQUIRE(full < 0.2);

        // Saintly: a blow that would leave Bea below 30% heals her a quarter first, once a minute.
        CHECK(blow(ada, *ac, *bc, bea, 0.32) == doctest::Approx(0.32 + 0.25 - full));
        CHECK(blow(ada, *ac, *bc, bea, 0.32) == doctest::Approx(0.32 - full)); // not again so soon
        CHECK(blow(ada, *ac, *bc, bea, 0.6) == doctest::Approx(0.6 - full));   // and not when it leaves her above

        // Cutthroat: physical blows to a target below 30% are 25% harder.
        CHECK(blow(ada, *ac, *bc, bea, 0.29) == doctest::Approx(0.29 - full * 1.25));
        CHECK(blow(ada, *ac, *bc, bea, 0.31) == doctest::Approx(0.31 - full)); // not above it
        // Bea has no Cutthroat: her blows are the same whatever Ada's health; Ada has no Saintly.
        const double back = 1.0 - blow(bea, *bc, *ac, ada, 1.0);
        CHECK(blow(bea, *bc, *ac, ada, 0.2) == doctest::Approx(0.2 - back));

        for (auto& bot : h.bots) bot->stop();
        h.pumpUntil(0.3, []
        { return false; });
    }
    std::filesystem::remove_all(dir, ec);
}
