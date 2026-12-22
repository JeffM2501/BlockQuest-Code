// Stage 15 milestone 11: achievements and titles (docs/ACHIEVEMENTS.md). The data loads and is
// checked against the rest of the content; schema v20 saves progress and the title; protocol v28
// carries them; and over real ENet kills, a rare and levels complete achievements, the party
// hears of them, and an earned title is worn on the nameplate while an unearned one is refused.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/net/ItemMessages.h"
#include "bq/net/QuestMessages.h"
#include "bq/persist/CharacterStore.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"

#include <algorithm>
#include <functional>
#include <memory>
#include <set>
#include <thread>

using namespace bq;

namespace
{

struct AchHarness
{
    vfs::AssetSystem assets;
    std::optional<GameContent> content;
    JobSystem jobs;
    std::unique_ptr<sim::GameServer> server;
    std::vector<std::unique_ptr<sim::BotClient>> bots;
    Clock::time_point start = Clock::now();
    double nextTick = 0.0;
    u64 tick = 0;
    u16 port = 0;

    explicit AchHarness(u16 p)
        : port(p)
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
        cfg.allowDebugSpawn = true;
        cfg.devCommands = true;
        cfg.noAggro = true;
        cfg.vfs = &assets.vfs;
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
        return *b.result(id);
    }
};

// A toast (ServerMessage) or a chat line.
bool heard(const sim::BotClient& b, std::string_view text)
{
    return std::any_of(b.messages().begin(), b.messages().end(), [&](const std::string& m)
    { return m.find(text) != std::string::npos; }) ||
        std::any_of(b.chat().begin(), b.chat().end(), [&](const net::ChatMessage& m)
    { return m.text.find(text) != std::string::npos; });
}

bool done(const sim::BotClient& b, const std::string& id)
{
    auto it = b.achievements().find(id);
    return it != b.achievements().end() && it->second.completed > 0;
}

const char* kCats = R"({"categories": [{"id": "c", "name": "C"}], "achievements": [)";

} // namespace

TEST_CASE("achievements: the data, its checks, schema v20 and protocol v28")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::string err;
    auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);
    const AchievementDatabase& adb = content->achievements;

    // About 60 to start, in every category, with titles to wear; every kind the plan names.
    CHECK(adb.all().size() >= 60);
    for (const auto& c : adb.categories())
        CHECK_MESSAGE(std::any_of(adb.all().begin(), adb.all().end(), [&](const AchievementDef& d)
        { return d.category == c.id; }),
            c.id);
    std::set<std::string> kinds, titles;
    for (const auto& d : adb.all())
    {
        kinds.insert(d.kind);
        if (!d.title.empty()) CHECK(titles.insert(d.title).second);
    }
    for (const char* k : {"kill", "dungeon", "world_boss", "quest", "fish", "level", "skill", "towns", "explore"}) CHECK_MESSAGE(kinds.contains(k), k);
    CHECK(titles.size() >= 10);
    // Each dungeon, normal and Heroic, each boss and rare, both world bosses, and level 30.
    for (const auto& d : content->dungeons.dungeons())
    {
        CHECK(std::any_of(adb.all().begin(), adb.all().end(), [&](const AchievementDef& a)
        { return a.kind == "dungeon" && a.of == std::vector<std::string>{d.id}; }));
        CHECK(std::any_of(adb.all().begin(), adb.all().end(), [&](const AchievementDef& a)
        { return a.kind == "dungeon" && a.of == std::vector<std::string>{d.id, "heroic"}; }));
    }
    for (const auto& c : content->combat.creatures())
        if (c.rare || c.worldBoss || (c.boss && !c.worldBoss))
            CHECK_MESSAGE(std::any_of(adb.all().begin(), adb.all().end(), [&](const AchievementDef& a)
            { return (a.kind == "kill" || a.kind == "world_boss") && a.of == std::vector<std::string>{c.id}; }),
                c.id);
    const AchievementDef* top = adb.find("level_30");
    REQUIRE(top);
    CHECK(top->stat());
    CHECK(top->n == static_cast<u32>(content->combat.progression().levelCap));

    // Matching: every `of` entry must be the subject or one of its tags.
    const AchievementDef* heroicDepths = adb.find("heroic_depths");
    REQUIRE(heroicDepths);
    CHECK(AchievementDatabase::matches(*heroicDepths, "depths", {"heroic"}));
    CHECK_FALSE(AchievementDatabase::matches(*heroicDepths, "depths", {}));
    CHECK_FALSE(AchievementDatabase::matches(*heroicDepths, "crypt", {"heroic"}));
    CHECK(AchievementDatabase::matches(*adb.find("kill_1"), "wolf", {}));
    CHECK(adb.byTitle(heroicDepths->title) == heroicDepths);
    CHECK(adb.byTitle("") == nullptr);

    // Bad data is refused.
    auto bad = [&](const std::string& body)
    {
        AchievementDatabase d;
        std::string e;
        CHECK_FALSE_MESSAGE(d.parse(std::string(kCats) + body + "]}", "test.json", &e), body);
        CHECK_FALSE(e.empty());
    };
    bad(R"({"id": "a", "name": "A", "text": "t", "category": "c", "kind": "dance"})");
    bad(R"({"id": "a", "name": "A", "text": "t", "category": "nope", "kind": "kill"})");
    bad(R"({"id": "a", "name": "A", "text": "t", "category": "c", "kind": "skill", "n": 5})");
    bad(R"({"id": "a", "name": "A", "text": "t", "category": "c", "kind": "level", "of": "x", "n": 5})");
    bad(R"({"id": "a", "name": "A", "text": "t", "category": "c", "kind": "kill", "points": 500})");
    bad(R"({"id": "a", "name": "A", "text": "t", "category": "c", "kind": "kill", "n": 0})");
    bad(R"({"id": "a", "name": "A", "text": "t", "category": "c", "kind": "kill", "title": "Much Too Long A Title For Anyone"})");
    bad(R"({"id": "a", "name": "A", "text": "t", "category": "c", "kind": "kill", "title": "T"}, {"id": "b", "name": "B", "text": "t", "category": "c", "kind": "kill", "title": "T"})");
    bad(R"({"id": "a", "name": "A", "text": "t", "category": "c", "kind": "kill"}, {"id": "a", "name": "A", "text": "t", "category": "c", "kind": "kill"})");
    {
        AchievementDatabase d;
        std::string e;
        CHECK_MESSAGE(d.parse(std::string(kCats) + R"({"id": "a", "name": "A", "text": "t", "category": "c", "kind": "kill", "of": ["wolf", "rare"], "n": 3}]})", "ok.json", &e), e);
        REQUIRE(d.find("a"));
        CHECK(d.find("a")->of == std::vector<std::string>{"wolf", "rare"});
        CHECK(d.find("a")->n == 3);
    }
    // What `of` names must exist, and stat targets must be reachable.
    {
        GameContent c = *content;
        std::string e;
        REQUIRE(c.achievements.parse(std::string(kCats) + R"({"id": "x1", "name": "X", "text": "t", "category": "c", "kind": "kill", "of": "no_such_beast"}]})", "x.json", &e));
        CHECK(achievementContentError(c).find("no_such_beast") != std::string::npos);
        c = *content;
        REQUIRE(c.achievements.parse(std::string(kCats) + R"({"id": "x2", "name": "X", "text": "t", "category": "c", "kind": "level", "n": 99}]})", "x.json", &e));
        CHECK(achievementContentError(c).find("level cap") != std::string::npos);
        c = *content;
        REQUIRE(c.achievements.parse(std::string(kCats) + R"({"id": "x3", "name": "X", "text": "t", "category": "c", "kind": "world_boss", "of": "bone_warden"}]})", "x.json", &e));
        CHECK_FALSE(achievementContentError(c).empty());
        CHECK(achievementContentError(*content).empty());
    }

    // Protocol v28: the state, and the title on the appearance.
    CHECK(net::kProtocolVersion >= 28);
    net::AchievementState s;
    s.full = true;
    s.title = "the Veteran";
    s.entries = {{"kill_100", 37, 0}, {"level_20", 20, 1766300000}};
    auto back = net::decodeAchievementState(net::encode(s));
    REQUIRE(back);
    CHECK(back->full);
    CHECK(back->title == s.title);
    CHECK(back->entries == s.entries);
    auto bytes = net::encode(s);
    bytes.pop_back();
    CHECK_FALSE(net::decodeAchievementState(bytes));
    net::EntityAppearance look;
    look.id = 7;
    look.title = "Dragonslayer";
    auto lb = net::decodeEntityAppearance(net::encode(look));
    REQUIRE(lb);
    CHECK(lb->title == "Dragonslayer");
    CHECK(std::string(net::nameOf(net::ActionKind::SetTitle)) == "set_title");

    // Schema v20: progress, completion dates and the title survive a save; a v19 file upgrades.
    persist::Database db;
    REQUIRE(db.open(":memory:"));
    REQUIRE(persist::store::migrate(db));
    CHECK(db.userVersion() >= 20); // later schemas (v21: deleted characters) keep v20's tables
    REQUIRE(persist::store::upsertAccount(db, {"hero", "Hero", "", "", 0, 0}));
    persist::CharacterRecord rec;
    rec.achievements = {{"kill_100", 37, 0}, {"level_20", 20, 1766300000}};
    rec.title = "the Veteran";
    persist::store::SaveRow row{"hero", rec, false};
    REQUIRE(persist::store::saveCharacters(db, std::span(&row, 1)));
    auto loaded = persist::store::loadCharacter(db, "hero");
    REQUIRE(loaded);
    CHECK(loaded->achievements == rec.achievements);
    CHECK(loaded->title == "the Veteran");

    persist::Database old;
    REQUIRE(old.open(":memory:"));
    REQUIRE(persist::store::migrate(old));
    REQUIRE(old.exec("DROP TABLE character_achievements;"));
    REQUIRE(old.setUserVersion(19));
    REQUIRE(persist::store::migrate(old)); // the title column is already there: kept
    CHECK(old.userVersion() == persist::kGameSchemaVersion);
    REQUIRE(persist::store::upsertAccount(old, {"hero", "Hero", "", "", 0, 0}));
    REQUIRE(persist::store::saveCharacters(old, std::span(&row, 1)));
    CHECK(persist::store::loadCharacter(old, "hero")->achievements == rec.achievements);
}

TEST_CASE("achievements: kills, a rare and levels complete them; the party hears; titles are worn when earned")
{
    AchHarness h(27371);
    auto& hero = h.addBot("Hero", {0.5f, 0.5f});
    auto& mate = h.addBot("Mate", {2.5f, 0.5f});
    REQUIRE(h.pumpUntil(15.0, [&]
    { return hero.character() && mate.character() && hero.self().maxHealth > 0 && mate.self().maxHealth > 0 && hero.achievementStates() > 0; }));
    REQUIRE(h.act(hero, net::ActionKind::PartyInvite, {}, {"Mate"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return mate.partyInvite().has_value(); }));
    REQUIRE(h.act(mate, net::ActionKind::PartyRespond, {1}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return hero.party() && hero.party()->members.size() == 2; }));
    CHECK_FALSE(done(hero, "kill_1"));

    // A kill counts for everyone who shares it: both complete First Blood, and each hears of the other's.
    auto kill = [&](const char* creature)
    {
        const glm::vec3 at = h.server->combatantOf(hero.entityId())->position + glm::vec3(1.5f, 0.0f, 0.0f);
        const net::NetId id = h.server->spawnCreature(creature, at);
        REQUIRE(id);
        h.server->debugKill(id, hero.entityId());
    };
    kill("wolf");
    REQUIRE(h.pumpUntil(3.0, [&]
    { return done(hero, "kill_1") && done(mate, "kill_1"); }));
    CHECK(h.server->achievementOf(hero.entityId(), "kill_1").second > 0);
    REQUIRE(h.pumpUntil(2.0, [&]
    { return heard(hero, "Achievement: First Blood") && heard(hero, "Mate earned the achievement [First Blood]") && heard(mate, "Hero earned the achievement [First Blood]"); }));
    // Counting goes on: Monster Slayer has 1 of 100.
    REQUIRE(h.pumpUntil(2.0, [&]
    { return hero.achievements().contains("kill_100") && hero.achievements().at("kill_100").progress == 1; }));
    CHECK(h.server->achievementOf(hero.entityId(), "kill_100") == std::pair<u32, i64>{1, 0});

    // A rare counts for its own and for "any rare".
    kill("greyjaw");
    REQUIRE(h.pumpUntil(3.0, [&]
    { return done(hero, "rare_greyjaw") && done(hero, "rare_1"); }));
    CHECK(hero.achievements().at("rare_10").progress == 1);
    CHECK_FALSE(done(hero, "rare_gutrot"));

    // A title not earned is refused; levels are stats, checked as they change.
    auto r = h.act(hero, net::ActionKind::SetTitle, {}, {"the Veteran"});
    CHECK_FALSE(r.ok);
    CHECK(h.server->titleOf(hero.entityId()).empty());
    REQUIRE(h.act(hero, net::ActionKind::ChooseClass, {}, {h.content->combat.starters().front()->id}).ok);
    REQUIRE(h.act(hero, net::ActionKind::SetLevel, {20}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return done(hero, "level_5") && done(hero, "level_10") && done(hero, "level_20"); }));
    CHECK(hero.achievements().at("level_30").progress == 20);
    REQUIRE(h.pumpUntil(2.0, [&]
    { return heard(hero, "You earned the title \"the Veteran\""); }));
    r = h.act(hero, net::ActionKind::SetTitle, {}, {"the Veteran"});
    REQUIRE_MESSAGE(r.ok, r.message);
    CHECK(h.server->titleOf(hero.entityId()) == "the Veteran");
    REQUIRE(h.pumpUntil(3.0, [&]
    {
        const net::EntityAppearance* a = mate.appearanceOf(hero.entityId());
        return hero.title() == "the Veteran" && a && a->title == "the Veteran";
    }));
    // None takes it off again.
    REQUIRE(h.act(hero, net::ActionKind::SetTitle, {}, {std::string()}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    {
        const net::EntityAppearance* a = mate.appearanceOf(hero.entityId());
        return hero.title().empty() && a && a->title.empty();
    }));
    // Mate never reached 20: its title stays out of reach.
    CHECK_FALSE(h.act(mate, net::ActionKind::SetTitle, {}, {"the Veteran"}).ok);
}
