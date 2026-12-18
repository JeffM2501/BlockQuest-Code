// Stage 14: classes in three tiers (a base class, a Path, House, Guild or School at 10, a
// specialization at 20), shared kits, the level cap of 30, and old saves whose specialization is gone.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/items/ActionBar.h"
#include "bq/persist/CharacterStore.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"

#include <algorithm>
#include <filesystem>
#include <functional>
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
