// Quests (docs/QUESTS.md): definitions and their checks, the quest log's rules and save format,
// and the two quest messages.
#include <doctest.h>

#include "bq/game/GameContent.h"
#include "bq/combat/CombatData.h"
#include "bq/net/QuestMessages.h"
#include "bq/quest/Dialogue.h"
#include "bq/quest/Quests.h"
#include "bq/vfs/AssetSystem.h"

#include <set>

using namespace bq;

namespace
{

const GameContent& content()
{
    static std::optional<GameContent> c = []
    {
        static vfs::AssetSystem assets;
        REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
        std::string err;
        auto loaded = loadGameContent(assets.vfs, &err);
        REQUIRE_MESSAGE(loaded, err);
        return loaded;
    }();
    return *c;
}

// Parses and validates one file against the real game data; the first error, or "".
std::string check(const std::string& json)
{
    QuestDatabase db;
    std::vector<std::string> errors;
    db.parse(json, "test.json", errors);
    if (errors.empty()) db.validate(&content().items, &content().combat, &content().blockRegistry, errors, &content().stamps, &content().worldgen.towns);
    return errors.empty() ? std::string() : errors.front();
}

std::string quest(const std::string& body) { return R"({"quests":[{"id":"q",)" + body + "}]}"; }

} // namespace

TEST_CASE("quests: the game's quests load, and each kind of giver is used")
{
    const QuestDatabase& db = content().quests;
    REQUIRE_FALSE(db.empty());
    std::set<QuestSourceKind> kinds;
    for (const auto& q : db.quests()) kinds.insert(q.giver.kind);
    CHECK(kinds.contains(QuestSourceKind::Npc));
    CHECK(kinds.contains(QuestSourceKind::Creature));
    CHECK(kinds.contains(QuestSourceKind::Block));
    CHECK(kinds.contains(QuestSourceKind::Item));
    const QuestDef* wolves = db.find("wolves_at_the_gate");
    REQUIRE(wolves);
    CHECK(wolves->giver.is(QuestSourceKind::Npc, "town_guard"));
    REQUIRE(wolves->turnIn);
    CHECK(db.givenBy(QuestSourceKind::Npc, "town_guard").size() >= 1);
    CHECK(db.turnedInAt(QuestSourceKind::Npc, "town_guard").size() >= 2); // the wolves and the bandit's note
    CHECK(db.blockMatters("bone_pile"));
    CHECK_FALSE(db.blockMatters("stone"));
    CHECK(objectiveText(wolves->objectives[0], &content().items, &content().combat) == "Kill Wolf");
}

TEST_CASE("quests: bad definitions are refused with a reason")
{
    const std::string ok = quest(R"("giver":{"npc":"town_guard"},"objectives":[{"kill":"wolf","count":2}])");
    CHECK(check(ok).empty());
    CHECK(check(quest(R"("giver":{"npc":"town_guard","item":"coal"},"objectives":[{"kill":"wolf"}])")).find("exactly one") != std::string::npos);
    CHECK(check(quest(R"("objectives":[{"kill":"wolf"}])")).find("giver") != std::string::npos);
    CHECK(check(quest(R"("giver":{"npc":"wolf"},"objectives":[{"kill":"wolf"}])")).find("isn't an npc") != std::string::npos);
    CHECK(check(quest(R"("giver":{"creature":"town_guard"},"objectives":[{"kill":"wolf"}])")).find("is an npc") != std::string::npos);
    CHECK(check(quest(R"("giver":{"block":"no_such_block"},"objectives":[{"kill":"wolf"}])")).find("unknown block") != std::string::npos);
    CHECK(check(quest(R"("giver":{"item":"no_such_item"},"objectives":[{"kill":"wolf"}])")).find("unknown item") != std::string::npos);
    CHECK(check(quest(R"("giver":{"npc":"town_guard"},"turn_in":{"creature":"wolf"},"objectives":[{"kill":"wolf"}])")).find("an npc, an org or a block") != std::string::npos);
    CHECK(check(quest(R"("giver":{"npc":"town_guard"},"objectives":[{"kill":"town_guard"}])")).find("is an npc") != std::string::npos);
    CHECK(check(quest(R"("giver":{"npc":"town_guard"},"objectives":[{"talk":"wolf"}])")).find("isn't an npc") != std::string::npos);
    CHECK(check(quest(R"("giver":{"npc":"town_guard"},"objectives":[{"kill":"wolf","gather":"coal"}])")).find("objective") != std::string::npos);
    CHECK(check(quest(R"("giver":{"npc":"town_guard"},"objectives":[{"kill":"wolf","count":0}])")).find("objective") != std::string::npos);
    CHECK(check(quest(R"("giver":{"npc":"town_guard"},"objectives":[{"gather":"no_such_item"}])")).find("unknown item") != std::string::npos);
    CHECK(check(quest(R"("giver":{"npc":"town_guard"},"requires":["nope"],"objectives":[{"kill":"wolf"}])")).find("unknown quest") != std::string::npos);
    CHECK(check(quest(R"("giver":{"npc":"town_guard"})")).find("turn_in") != std::string::npos); // nothing to do, nowhere to go
    CHECK(check(quest(R"("giver":{"npc":"town_guard"},"objectives":[{"kill":"wolf"}],"rewards":{"items":[{"item":"nope"}]})")).find("reward") != std::string::npos);
    CHECK(check(R"({"quests":[{"id":"a","giver":{"npc":"town_guard"},"objectives":[{"kill":"wolf"}]},
                              {"id":"a","giver":{"npc":"town_guard"},"objectives":[{"kill":"wolf"}]}]})")
              .find("twice") != std::string::npos);
}

TEST_CASE("quests: visit and script objectives")
{
    // Visit: a POI, a town part or a town type; one place; never a dungeon room.
    for (const char* place : {"crypt_entrance", "ranch_sheep", "walled_town"})
        CHECK_MESSAGE(check(quest(std::string(R"("giver":{"npc":"town_guard"},"objectives":[{"visit":")") + place + R"("}])")).empty(), place);
    CHECK(check(quest(R"("giver":{"npc":"town_guard"},"objectives":[{"visit":"atlantis"}])")).find("unknown place") != std::string::npos);
    CHECK(check(quest(R"("giver":{"npc":"town_guard"},"objectives":[{"visit":"crypt_hall"}])")).find("dungeon room") != std::string::npos);
    CHECK(check(quest(R"("giver":{"npc":"town_guard"},"objectives":[{"visit":"shrine","count":50}])")).empty());
    CHECK(check(quest(R"("giver":{"npc":"town_guard"},"objectives":[{"visit":"shrine","count":51}])")).find("count is 1..50") != std::string::npos);
    // Script: any key, any count.
    CHECK(check(quest(R"("giver":{"npc":"town_guard"},"objectives":[{"script":"ring_the_bells","count":3}])")).empty());
    CHECK(check(quest(R"("giver":{"npc":"town_guard"},"objectives":[{"script":""}])")).find("objective") != std::string::npos);

    QuestDatabase db;
    std::vector<std::string> errors;
    db.parse(R"({"quests":[{"id":"q","giver":{"npc":"town_guard"},
        "objectives":[{"visit":"crypt_entrance"},{"script":"ring_the_bells","count":3},{"collect":"coal","count":2},{"use":"bone_pile"}]}]})",
        "v.json", errors);
    REQUIRE(errors.empty());
    CHECK(db.anyVisits());
    const QuestDef& q = *db.find("q");
    CHECK(objectiveText(q.objectives[0], nullptr, nullptr) == "Find the crypt entrance");
    CHECK(objectiveText(q.objectives[1], nullptr, nullptr) == "Ring the bells");
    CHECK(objectiveText(q.objectives[3], nullptr, nullptr) == "Use the bone pile");
    CHECK_FALSE(content().quests.find("wolves_at_the_gate") == nullptr);

    QuestLog log;
    REQUIRE(log.accept(q));
    CHECK(log.progress(db, ObjectiveKind::Script, "ring_the_bells", 2));
    CHECK_FALSE(log.progress(db, ObjectiveKind::Script, "crypt_entrance", 1)); // keys are per kind
    CHECK_FALSE(log.progress(db, ObjectiveKind::Visit, "crypt_entrance", 1)); // visits go through visit()
    CHECK(log.visit(db, "crypt_entrance", 77));
    CHECK_FALSE(log.visit(db, "crypt_entrance", 78)); // once is enough
    CHECK(log.setProgress(q, 1, 50));                                          // clamped to 3
    CHECK(log.find("q")->progress == std::vector<u32>{1, 3, 0, 0});
    CHECK_FALSE(log.setProgress(q, 1, 3));                                     // no change
    CHECK_FALSE(log.setProgress(q, 2, 1));                                     // collect: the bag counts
    CHECK_FALSE(log.setProgress(q, 9, 1));
    CHECK(log.setProgress(q, 0, 0));

    // The shipped example: a visit and a script step, and the script that reports it.
    const QuestDef* crypt = content().quests.find("into_the_crypt");
    REQUIRE(crypt);
    REQUIRE(crypt->objectives.size() == 2);
    CHECK(crypt->objectives[0].kind == ObjectiveKind::Visit);
    CHECK(crypt->objectives[1].kind == ObjectiveKind::Script);
    CHECK(crypt->objectives[1].target == "enter_crypt");
    CHECK(content().quests.anyVisits());
}

TEST_CASE("quests: visiting several different places")
{
    QuestDatabase db;
    std::vector<std::string> errors;
    db.parse(R"({"quests":[{"id":"tour","giver":{"npc":"town_guard"},"turn_in":{"npc":"town_guard"},
        "objectives":[{"visit":"shrine","count":3},{"visit":"walled_town"},{"visit":"wolf_den","count":2,"party":false}]}]})",
        "t.json", errors);
    REQUIRE(errors.empty());
    const QuestDef& q = *db.find("tour");
    CHECK(objectiveText(q.objectives[0], nullptr, nullptr) == "Find 3 different shrines");
    CHECK(objectiveText(q.objectives[1], nullptr, nullptr) == "Find the walled town");

    QuestLog log;
    REQUIRE(log.accept(q));
    CHECK(log.visit(db, "shrine", 1));
    CHECK_FALSE(log.visit(db, "shrine", 1));  // the same shrine again
    CHECK(log.visit(db, "shrine", 2, true));  // a party member at another one
    CHECK_FALSE(log.visit(db, "wolf_den", 9, true)); // not shared
    CHECK(log.visit(db, "wolf_den", 9));
    CHECK(log.visit(db, "walled_town", 1)); // keys are per objective: town 1 isn't shrine 1
    CHECK(log.find("tour")->progress == std::vector<u32>{2, 1, 1});

    // Saved and loaded, the places come back: the same shrine still doesn't count twice.
    QuestLog back = QuestLog::fromJson(log.toJson(), db);
    CHECK(back == log);
    CHECK_FALSE(back.visit(db, "shrine", 2));
    CHECK(back.visit(db, "shrine", 3));
    CHECK_FALSE(back.visit(db, "shrine", 4)); // done: 3 of 3
    CHECK(back.find("tour")->progress[0] == 3);

    // A script lowering the count forgets the latest places, so they count again.
    CHECK(back.setProgress(q, 0, 1));
    CHECK(back.find("tour")->visited[0] == std::vector<u64>{1});
    CHECK(back.visit(db, "shrine", 3));

    // Junk in a save: more places than the count, repeats and wrong types are dropped.
    const QuestLog junk = QuestLog::fromJson(R"({"active":[{"id":"tour","progress":[2,0,0],"visited":[[5,5,6,7,"x"],[1],[]]}],"done":[]})", db);
    REQUIRE(junk.find("tour"));
    CHECK(junk.find("tour")->visited[0] == std::vector<u64>{5, 6});
    CHECK((junk.find("tour")->visited.size() < 2 || junk.find("tour")->visited[1].empty())); // progress 0: no places
}

TEST_CASE("quests: which objectives a party shares")
{
    QuestDatabase db;
    std::vector<std::string> errors;
    db.parse(R"({"quests":[{"id":"q","giver":{"npc":"town_guard"},"objectives":[
        {"kill":"wolf"},{"visit":"shrine"},{"talk":"town_guard"},{"use":"bone_pile"},
        {"gather":"coal"},{"craft":"coal"},{"script":"k"},{"collect":"coal"},
        {"kill":"skeleton","party":false},{"gather":"wood","party":true}]}]})",
        "p.json", errors);
    REQUIRE(errors.empty());
    std::vector<bool> shared;
    for (const auto& o : db.find("q")->objectives) shared.push_back(o.party);
    CHECK(shared == std::vector<bool>{true, true, true, true, false, false, false, false, false, true});
    CHECK(check(quest(R"("giver":{"npc":"town_guard"},"turn_in":{"npc":"town_guard"},"objectives":[{"collect":"coal","party":true}])")).find("party") != std::string::npos);

    QuestLog log;
    REQUIRE(log.accept(*db.find("q")));
    CHECK(log.progress(db, ObjectiveKind::Kill, "wolf", 1, true));
    CHECK_FALSE(log.progress(db, ObjectiveKind::Kill, "skeleton", 1, true)); // not shared
    CHECK(log.progress(db, ObjectiveKind::Kill, "skeleton", 1));             // your own kill
    CHECK_FALSE(log.progress(db, ObjectiveKind::Gather, "coal", 1, true));
    CHECK(log.progress(db, ObjectiveKind::Gather, "wood", 1, true));
    CHECK(log.find("q")->progress == std::vector<u32>{1, 0, 0, 0, 0, 0, 0, 0, 1, 1});
}

TEST_CASE("quests: gear rewards")
{
    auto withGear = [](const std::string& gear)
    { return quest(R"("giver":{"npc":"town_guard"},"objectives":[{"kill":"wolf"}],"rewards":{"gear":[)" + gear + "]}"); };
    CHECK(check(withGear(R"({"gear":"sword","parts":{"blade":"blade:iron","hilt":"hide_wrap:wolf_leather"},"affixes":["glowing"],"upgrade":5})")).empty());
    CHECK(check(withGear(R"({"gear":"boots","parts":{"soles":"boot_soles:leather"},"affixes":["swift","steady"]})")).empty());
    CHECK(check(withGear(R"({"gear":"nope","parts":{}})")).find("unknown gear") != std::string::npos);
    CHECK(check(withGear(R"({"gear":"sword","parts":{"hilt":"hilt:oak"}})")).find("needs a blade") != std::string::npos);
    CHECK(check(withGear(R"({"gear":"sword","parts":{"blade":"blade:iron","hilt":"hilt:oak","pommel":"hilt:oak"}})")).find("no part slot") != std::string::npos);
    CHECK(check(withGear(R"({"gear":"sword","parts":{"blade":"hilt:oak","hilt":"hilt:oak"}})")).find("doesn't take") != std::string::npos);
    CHECK(check(withGear(R"({"gear":"sword","parts":{"blade":"blade:oak","hilt":"hilt:oak"}})")).find("can't be made of") != std::string::npos);
    CHECK(check(withGear(R"({"gear":"sword","parts":{"blade":"blade:mithril","hilt":"hilt:oak"}})")).find("unknown material") != std::string::npos);
    CHECK(check(withGear(R"({"gear":"sword","parts":{"blade":"blade","hilt":"hilt:oak"}})")).find("part:material") != std::string::npos);
    CHECK(check(withGear(R"({"gear":"sword","parts":{"blade":"blade:iron","hilt":"hilt:oak"},"affixes":["swift"]})")).find("doesn't go on that slot") != std::string::npos);
    CHECK(check(withGear(R"({"gear":"sword","parts":{"blade":"blade:iron","hilt":"hilt:oak"},"affixes":["glowing","glowing"]})")).find("twice") != std::string::npos);
    CHECK(check(withGear(R"({"gear":"ring","parts":{"band":"band:iron","gem":"gem_setting:ruby"},"affixes":["glowing","swift","tireless"]})")).find("at most") != std::string::npos);
    CHECK(check(withGear(R"({"gear":"sword","parts":{"blade":"blade:iron","hilt":"hilt:oak"},"affixes":["nope"]})")).find("unknown affix") != std::string::npos);
    CHECK(check(withGear(R"({"gear":"sword","parts":{"blade":"blade:iron","hilt":"hilt:oak"},"upgrade":6})")).find("upgrade") != std::string::npos);

    // Parts come back in the template's slot order (JSON objects don't keep theirs), and the
    // reward line names the piece as the bag would.
    QuestDatabase db;
    std::vector<std::string> errors;
    db.parse(withGear(R"({"gear":"sword","parts":{"hilt":"hilt:oak","guard":"guard:steel","blade":"blade:steel"},"affixes":["glowing"],"upgrade":1})"), "g.json", errors);
    db.validate(&content().items, &content().combat, &content().blockRegistry, errors);
    REQUIRE(errors.empty());
    db.orderGearParts(content().items);
    const auto& parts = db.find("q")->reward.gear.front().parts;
    REQUIRE(parts.size() == 3);
    CHECK(parts[0].slot == "blade");
    CHECK(parts[1].slot == "hilt");
    CHECK(parts[2].slot == "guard");
    CHECK(rewardText(db.find("q")->reward, content().items) == "Glowing Steel Sword +1");

    // The shipped example rewards one, ordered by load().
    const QuestDef* crypt = content().quests.find("into_the_crypt");
    REQUIRE(crypt);
    REQUIRE(crypt->reward.gear.size() == 1);
    CHECK(crypt->reward.gear.front().parts.front().slot == "blade");
    CHECK(rewardText(crypt->reward, content().items) == "180 XP, 20 gold, Glowing Iron Sword +1, +250 townsfolk");
}

TEST_CASE("quests: the log's rules")
{
    QuestDatabase db;
    std::vector<std::string> errors;
    db.parse(R"({"quests":[
        {"id":"first","giver":{"npc":"town_guard"},"turn_in":{"npc":"town_guard"},
         "objectives":[{"kill":"wolf","count":3},{"collect":"coal","count":5},{"gather":"coal","count":2}]},
        {"id":"second","level":3,"requires":["first"],"giver":{"npc":"town_guard"},"objectives":[{"kill":"wolf"}]},
        {"id":"again","repeatable":true,"giver":{"block":"bone_pile"},"objectives":[{"kill":"skeleton"}]}]})",
        "log.json", errors);
    db.validate(&content().items, &content().combat, &content().blockRegistry, errors);
    REQUIRE(errors.empty());
    const QuestDef& first = *db.find("first");
    const QuestDef& second = *db.find("second");
    const QuestDef& again = *db.find("again");

    QuestLog log;
    CHECK(log.offerBlocker(first, 1).empty());
    CHECK(log.offerBlocker(second, 5) == "Not yet");       // needs "first"
    CHECK(log.offerBlocker(second, 1).find("level 3") != std::string::npos);
    REQUIRE(log.accept(first));
    CHECK_FALSE(log.accept(first));
    CHECK_FALSE(log.offerBlocker(first, 1).empty());       // already on it

    // Progress goes to matching objectives only, and stops at the count.
    CHECK_FALSE(log.progress(db, ObjectiveKind::Kill, "bandit", 1));
    CHECK(log.progress(db, ObjectiveKind::Kill, "wolf", 2));
    CHECK(log.progress(db, ObjectiveKind::Kill, "wolf", 5));
    CHECK_FALSE(log.progress(db, ObjectiveKind::Kill, "wolf", 1)); // already full
    CHECK(log.progress(db, ObjectiveKind::Gather, "coal", 2));
    CHECK_FALSE(log.progress(db, ObjectiveKind::Collect, "coal", 5)); // the bag counts collect objectives
    const ActiveQuest& a = *log.find("first");
    CHECK(a.progress == std::vector<u32>{3, 0, 2});

    Inventory bag;
    CHECK(log.count(first, a, 1, &bag) == 0);
    CHECK_FALSE(log.objectivesMet(first, a, &bag));
    bag.add({"coal", "", 9}, content().items);
    CHECK(log.count(first, a, 1, &bag) == 5); // capped at the count
    CHECK(log.objectivesMet(first, a, &bag));

    log.complete(first);
    CHECK_FALSE(log.find("first"));
    CHECK(log.isDone("first"));
    CHECK_FALSE(log.offerBlocker(first, 1).empty()); // done, not repeatable
    CHECK(log.offerBlocker(second, 3).empty());      // the next one opens up

    REQUIRE(log.accept(again));
    log.complete(again);
    CHECK_FALSE(log.isDone("again"));                // repeatable: offered again
    CHECK(log.offerBlocker(again, 1).empty());

    CHECK(log.accept(second));
    CHECK(log.abandon("second"));
    CHECK_FALSE(log.abandon("second"));

    // The log is full at kMaxActive.
    QuestLog full;
    for (size_t i = 0; i < QuestLog::kMaxActive; ++i) full.active.push_back({"x" + std::to_string(i), {}});
    CHECK(full.offerBlocker(first, 1) == "Your quest log is full");
}

TEST_CASE("quests: the log saves and loads, dropping what the data no longer has")
{
    const QuestDatabase& db = content().quests;
    QuestLog log;
    REQUIRE(log.accept(*db.find("wolves_at_the_gate")));
    REQUIRE(log.progress(db, ObjectiveKind::Kill, "wolf", 3));
    log.done = {"a_letter_for_the_smith"};
    const QuestLog back = QuestLog::fromJson(log.toJson(), db);
    CHECK(back == log);
    // Unknown quests go, progress is clamped, junk reads as an empty log.
    const QuestLog cleaned = QuestLog::fromJson(
        R"({"active":[{"id":"gone","progress":[1]},{"id":"wolves_at_the_gate","progress":[99,1]}],"done":["gone","rest_for_the_restless"]})", db);
    REQUIRE(cleaned.active.size() == 1);
    CHECK(cleaned.active[0].progress == std::vector<u32>{4, 1}); // clamped to each objective's count
    CHECK(cleaned.done == std::vector<std::string>{"rest_for_the_restless"});
    CHECK(QuestLog::fromJson("not json", db).active.empty());
    CHECK(QuestLog::fromJson("", db).done.empty());
}

TEST_CASE("quests: QuestLogState and QuestOffer round-trip and refuse junk")
{
    net::QuestLogState s;
    s.active = {{"wolves_at_the_gate", {3, 1}}, {"rest_for_the_restless", {0}}};
    s.done = {"a", "b"};
    auto back = net::decodeQuestLogState(net::encode(s));
    REQUIRE(back);
    REQUIRE(back->active.size() == 2);
    CHECK(back->active[0].id == "wolves_at_the_gate");
    CHECK(back->active[0].progress == std::vector<u16>{3, 1});
    CHECK(back->done == s.done);

    net::QuestOffer o;
    o.source = static_cast<u8>(QuestSourceKind::Block);
    o.cell = {4, -2, 9};
    o.name = "Bone pile";
    o.shop = true;
    o.entries = {{"rest_for_the_restless", net::QuestOfferState::Offer}, {"x", net::QuestOfferState::TurnIn}};
    auto ob = net::decodeQuestOffer(net::encode(o));
    REQUIRE(ob);
    CHECK(ob->cell == glm::ivec3(4, -2, 9));
    CHECK(ob->name == "Bone pile");
    CHECK(ob->shop);
    REQUIRE(ob->entries.size() == 2);
    CHECK(ob->entries[1].state == net::QuestOfferState::TurnIn);
    CHECK(net::decodeQuestOffer(net::encode(net::QuestOffer{}))->entries.empty()); // "close the dialog"

    // Truncated, wrong type, bad enums.
    auto pkt = net::encode(o);
    pkt.pop_back();
    CHECK_FALSE(net::decodeQuestOffer(pkt));
    CHECK_FALSE(net::decodeQuestLogState(net::encode(o)));
    o.source = 9;
    CHECK_FALSE(net::decodeQuestOffer(net::encode(o)));
    net::QuestLogState bad;
    bad.active = {{"", {}}};
    CHECK_FALSE(net::decodeQuestLogState(net::encode(bad)));
}

TEST_CASE("quests: choose_one rewards, time limits and chains (Stage 11 milestone 10)")
{
    // A reward to choose, a time limit and a chain, as the file has them.
    QuestDatabase db;
    std::vector<std::string> errors;
    db.parse(R"({"quests": [
        {"id": "first", "giver": {"npc": "town_guard"}, "turn_in": {"npc": "town_guard"}},
        {"id": "second", "giver": {"npc": "town_guard"}, "requires": ["first"], "time_limit_seconds": 90,
         "objectives": [{"kill": "wolf", "count": 2}]},
        {"id": "third", "giver": {"npc": "town_guard"}, "turn_in": {"npc": "town_guard"}, "requires": ["second"],
         "rewards": {"xp": 50, "choose_one": [{"item": "leather", "count": 2},
            {"gear": "sword", "parts": {"blade": "blade:iron", "hilt": "hilt:oak", "guard": "guard:iron"}}]}}],
      "chains": [{"id": "saga", "name": "The Saga", "quests": ["first", "second", "third"]}]})",
        "test.json", errors);
    REQUIRE(errors.empty());
    db.validate(&content().items, &content().combat, &content().blockRegistry, errors);
    REQUIRE_MESSAGE(errors.empty(), errors.front());
    db.orderGearParts(content().items);
    const QuestDef* third = db.find("third");
    REQUIRE(third);
    REQUIRE(third->reward.chooseOne.size() == 2);
    CHECK(third->reward.chooseOne[0].items.size() == 1);
    CHECK(third->reward.chooseOne[1].gear.size() == 1);
    CHECK(rewardText(third->reward, content().items).starts_with("50 XP, one of: 2 x Leather / "));
    CHECK(db.find("second")->timeLimit == 90);
    CHECK(third->timeLimit == 0);
    size_t chapter = 0;
    REQUIRE(db.chainOf("second", &chapter));
    CHECK(chapter == 2);
    CHECK(db.chainOf("third")->name == "The Saga");
    CHECK_FALSE(db.chainOf("nothing"));

    // Refused, with a reason.
    CHECK(check(quest(R"("giver": {"npc": "town_guard"}, "turn_in": {"npc": "town_guard"}, "rewards": {"choose_one": [{"item": "leather"}]})"))
              .find("choose_one needs 2..6 options") != std::string::npos);
    CHECK(check(quest(R"("giver": {"npc": "town_guard"}, "objectives": [{"kill": "wolf"}], "rewards": {"choose_one": [{"item": "leather"}, {"item": "hide"}]})"))
              .find("choose_one needs a turn_in") != std::string::npos);
    CHECK(check(quest(R"("giver": {"npc": "town_guard"}, "turn_in": {"npc": "town_guard"}, "rewards": {"choose_one": [{"gold": 5}, {"item": "hide"}]})"))
              .find("each choose_one option is") != std::string::npos);
    CHECK(check(quest(R"("giver": {"npc": "town_guard"}, "turn_in": {"npc": "town_guard"}, "rewards": {"choose_one": [{"item": "nope"}, {"item": "hide"}]})"))
              .find("unknown item 'nope'") != std::string::npos);
    CHECK(check(quest(R"("giver": {"npc": "town_guard"}, "turn_in": {"npc": "town_guard"}, "time_limit_seconds": 0)")).find("time_limit_seconds must be 1..86400") !=
        std::string::npos);
    const std::string two = R"({"id": "a", "giver": {"npc": "town_guard"}, "turn_in": {"npc": "town_guard"}},
        {"id": "b", "giver": {"npc": "town_guard"}, "turn_in": {"npc": "town_guard"}},
        {"id": "r", "giver": {"npc": "town_guard"}, "turn_in": {"npc": "town_guard"}, "repeatable": true, "requires": ["a"]})";
    CHECK(check(R"({"quests": [)" + two + R"(], "chains": [{"id": "c", "quests": ["a", "b"]}]})") == "chain c: 'b' (chapter 2) must require 'a'");
    CHECK(check(R"({"quests": [)" + two + R"(], "chains": [{"id": "c", "quests": ["a", "zzz"]}]})") == "chain c: unknown quest 'zzz'");
    CHECK(check(R"({"quests": [)" + two + R"(], "chains": [{"id": "c", "quests": ["a", "r"]}]})") == "chain c: 'r' is repeatable (a chapter is done once)");
    CHECK(check(R"({"quests": [)" + two + R"(], "chains": [{"id": "c", "quests": ["a"]}]})").find("2..20 quests") != std::string::npos);
    const std::string linked = R"({"id": "a", "giver": {"npc": "town_guard"}, "turn_in": {"npc": "town_guard"}},
        {"id": "b", "giver": {"npc": "town_guard"}, "turn_in": {"npc": "town_guard"}, "requires": ["a"]})";
    CHECK(check(R"({"quests": [)" + linked + R"(], "chains": [{"id": "c", "quests": ["a", "b"]}]})").empty());
    CHECK(check(R"({"quests": [)" + linked + R"(], "chains": [{"id": "c", "quests": ["a", "b"]}, {"id": "d", "quests": ["a", "b"]}]})") ==
        "chain d: 'a' is already a chapter of a chain");

    // The clock: accepting starts it; running out takes the quest out of the log (not done).
    QuestLog log;
    REQUIRE(log.accept(*db.find("second")));
    REQUIRE(log.accept(*db.find("first")));
    CHECK(log.find("second")->timeLeft == 90);
    CHECK(log.find("first")->timeLeft == 0);
    CHECK(log.runClock(60).empty());
    CHECK(log.find("second")->timeLeft == 30);

    // Saved and loaded with what's left; a newly timed quest gets a full clock.
    const QuestLog back = QuestLog::fromJson(log.toJson(), db);
    CHECK(back == log);
    CHECK(QuestLog::fromJson(R"({"active": [{"id": "second", "progress": [1]}]})", db).find("second")->timeLeft == 90);
    CHECK(QuestLog::fromJson(R"({"active": [{"id": "second", "progress": [1], "time_left": 5000}]})", db).find("second")->timeLeft == 90);
    CHECK(QuestLog::fromJson(R"({"active": [{"id": "first", "progress": [], "time_left": 50}]})", db).find("first")->timeLeft == 0);

    CHECK(log.runClock(45) == std::vector<std::string>{"second"});
    CHECK_FALSE(log.find("second"));
    CHECK_FALSE(log.isDone("second"));
    CHECK(log.offerBlocker(*db.find("second"), 1) == "Not yet"); // "first" isn't done; taking it again is fine once it is
    CHECK(log.find("first"));

    // The wire carries the clock.
    net::QuestLogState s;
    s.active = {{"second", {1}, 77}};
    auto m = net::decodeQuestLogState(net::encode(s));
    REQUIRE(m);
    CHECK(m->active[0].timeLeft == 77);
    s.active[0].timeLeft = 90000;
    CHECK_FALSE(net::decodeQuestLogState(net::encode(s)));

    // The shipped showcase: The Guard's Watch, its last chapter timed with a reward to choose.
    const QuestDatabase& game = content().quests;
    REQUIRE(game.chainOf("the_last_watch", &chapter));
    CHECK(chapter == 3);
    CHECK(game.chainOf("wolves_at_the_gate")->id == "the_guards_watch");
    CHECK(game.find("the_last_watch")->timeLimit == 900);
    CHECK(game.find("the_last_watch")->reward.chooseOne.size() == 3);
}

TEST_CASE("quests: the shipped escort and defend quests (Stage 11 milestone 11)")
{
    // The Pilgrim's Way: an escort, then a defence, each a script step that party members share.
    const QuestDatabase& game = content().quests;
    const QuestDef* road = game.find("the_pilgrims_road");
    const QuestDef* vigil = game.find("vigil_at_the_shrine");
    REQUIRE(road);
    REQUIRE(vigil);
    REQUIRE(road->objectives.size() == 1);
    CHECK(road->objectives[0].kind == ObjectiveKind::Script);
    CHECK(road->objectives[0].target == "escort_pilgrim");
    CHECK(road->objectives[0].party);
    REQUIRE(vigil->objectives.size() == 1);
    CHECK(vigil->objectives[0].target == "shrine_vigil");
    CHECK(vigil->prerequisites == std::vector<std::string>{"the_pilgrims_road"});
    size_t chapter = 0;
    REQUIRE(game.chainOf("vigil_at_the_shrine", &chapter));
    CHECK(chapter == 2);
    CHECK(game.chainOf("the_pilgrims_road")->id == "the_pilgrims_way");

    // The pilgrim: passive (never fights, can be attacked), not an npc, with the ward's hooks.
    const CreatureDef* pilgrim = content().combat.creature("pilgrim");
    REQUIRE(pilgrim);
    CHECK(pilgrim->passive);
    CHECK_FALSE(pilgrim->npc);
    CHECK(pilgrim->faction == "townsfolk");
    CHECK(pilgrim->script == "assets:/scripts/creatures/quest_ward.lua");
    for (const auto& c : content().combat.creatures())
        if (c.passive) CHECK_FALSE(c.npc);
}

TEST_CASE("quests: bounty contracts, their checks, the log's record of them and the shipped board (Stage 11 milestone 12)")
{
    // A contract is repeatable, given by a block, and needs no other quest.
    QuestDatabase db;
    std::vector<std::string> errors;
    db.parse(R"({"quests": [
        {"id": "wanted", "bounty": true, "giver": {"block": "bounty_board"}, "turn_in": {"org": "bounty_hunters_guild"},
         "objectives": [{"kill": "wolf", "count": 2}]},
        {"id": "plain", "giver": {"npc": "town_guard"}, "turn_in": {"npc": "town_guard"}}]})",
        "t.json", errors);
    REQUIRE_MESSAGE(errors.empty(), (errors.empty() ? "" : errors.front()));
    CHECK(db.find("wanted")->bounty);
    CHECK(db.find("wanted")->repeatable);
    CHECK_FALSE(db.find("plain")->bounty);
    const std::string t = R"("turn_in": {"org": "bounty_hunters_guild"})";
    CHECK(check(R"({"quests": [{"id": "b", "bounty": true, "giver": {"npc": "town_guard"}, )" + t + "}]}").find("given by a block") != std::string::npos);
    CHECK(check(R"({"quests": [{"id": "a", "giver": {"npc": "town_guard"}, )" + t + R"(},
        {"id": "b", "bounty": true, "giver": {"block": "bounty_board"}, "requires": ["a"], )" +
              t + "}]}")
              .find("can't require") != std::string::npos);
    CHECK(check(R"({"quests": [{"id": "b", "bounty": true, "giver": {"block": "bounty_board"}, )" + t + "}]}") == "");

    // The log keeps the rotation each contract was done in, forgets older ones, and saves them.
    QuestLog log;
    log.markContract("wanted", 100);
    CHECK(log.contractDone("wanted", 100));
    CHECK_FALSE(log.contractDone("wanted", 101));
    log.markContract("other", 102); // 100 is older: forgotten
    CHECK(log.contracts.size() == 1);
    log.markContract("wanted", 102);
    QuestDatabase both;
    both.parse(R"({"quests": [{"id": "wanted", "bounty": true, "giver": {"block": "bounty_board"}, "turn_in": {"block": "bounty_board"}},
        {"id": "other", "bounty": true, "giver": {"block": "bounty_board"}, "turn_in": {"block": "bounty_board"}},
        {"id": "plain", "giver": {"npc": "town_guard"}, "turn_in": {"npc": "town_guard"}}]})",
        "t.json", errors);
    REQUIRE(errors.empty());
    const QuestLog back = QuestLog::fromJson(log.toJson(), both);
    CHECK(back.contracts == log.contracts);
    // Junk: unknown ids, quests that aren't contracts, bad numbers.
    const QuestLog junk = QuestLog::fromJson(R"({"active": [], "done": [], "contracts": {"nope": 5, "plain": 5, "other": -1, "wanted": 7}})", both);
    CHECK(junk.contracts.size() == 1);
    CHECK(junk.contracts.at("wanted") == 7);
    CHECK(QuestLog::fromJson(R"({"active": [], "done": [], "contracts": [1, 2]})", both).contracts.empty());

    // The shipped board: ten contracts from levels 1 to 7, each from the board, handed in to a
    // Bounty Hunter, paying gold, Bounty Hunters Guild standing and a voucher.
    const QuestDatabase& game = content().quests;
    size_t contracts = 0;
    for (const QuestDef* q : game.givenBy(QuestSourceKind::Block, "bounty_board"))
    {
        CAPTURE(q->id);
        CHECK(q->bounty);
        ++contracts;
        REQUIRE(q->turnIn);
        CHECK(q->turnIn->is(QuestSourceKind::Org, "bounty_hunters_guild"));
        CHECK(q->reward.gold > 0);
        CHECK(std::any_of(q->reward.reputation.begin(), q->reward.reputation.end(), [](const auto& r)
        { return r.first == "bounty_hunters_guild"; }));
        CHECK(std::any_of(q->reward.items.begin(), q->reward.items.end(), [](const auto& s)
        { return s.item == "artificer_voucher"; }));
    }
    CHECK(contracts == 10);
    CHECK(content().blockRegistry.find("bounty_board").has_value());
    const CreatureDef* hunter = content().combat.creature("bounty_hunter");
    REQUIRE(hunter);
    CHECK(hunter->npc);
    CHECK(hunter->org == "bounty_hunters_guild");
    CHECK(content().config.bounties.minPosted == 3);
    CHECK(content().config.bounties.maxPosted == 5);
    CHECK(content().config.bounties.rotationMinutes == 24.0);
    // Both guild halls have a board and a Bounty Hunter's post.
    for (const char* hall : {"guild_adventurers", "hold_guildhall"})
    {
        CAPTURE(hall);
        const CookedStamp* s = content().stamps.find(hall);
        REQUIRE(s);
        CHECK(std::any_of(s->meta.markers.begin(), s->meta.markers.end(), [](const auto& m)
        { return m.tag == "bounty_hunter"; }));
    }
}

TEST_CASE("quests: a chain per biome and the crypt's lead-ins (Stage 11 milestone 15)")
{
    const GameContent& c = content();
    const QuestDatabase& game = c.quests;
    // Each biome's chain: its giver, the town types it stands in, and the stall or room it stands at.
    struct Biome
    {
        const char* biome;
        const char* chain;
        const char* giver;
        const char* part;
        std::vector<const char*> towns;
    };
    const std::vector<Biome> biomes = {
        {"plains", "the_reeves_troubles", "village_reeve", "stall_wardens", {"walled_town", "city"}},
        {"forest", "the_foresters_call", "forester", "stall_wardens", {"walled_town", "city"}},
        {"hills", "the_hill_wardens_watch", "hill_warden", "stall_wardens", {"walled_town", "city"}},
        {"desert", "sands_of_the_sun", "desert_scout", "stall_scout", {"desert_town"}},
        {"snow", "the_long_winter", "snow_trapper", "stall_trapper", {"snow_village"}},
        {"mountains", "the_thanes_oath", "hold_thane", "hold_hall", {"mountain_hold"}},
    };
    // The lair script's table: quest -> foe and giver (scripts/quests/lairs.lua).
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    const auto lairs = assets.vfs.readText("assets:/scripts/quests/lairs.lua");
    REQUIRE(lairs);
    auto lairOf = [&](const std::string& quest) -> std::pair<std::string, std::string>
    {
        const size_t at = lairs->find("\n  " + quest + " = { foe = \"");
        if (at == std::string::npos) return {};
        const size_t f = lairs->find('"', at) + 1;
        const std::string foe = lairs->substr(f, lairs->find('"', f) - f);
        const size_t g = lairs->find("giver = \"", at) + 9;
        return {foe, lairs->substr(g, lairs->find('"', g) - g)};
    };

    int lowest = 100, highest = 0;
    for (const auto& b : biomes)
    {
        CAPTURE(b.chain);
        const QuestChain* chain = nullptr;
        for (const auto& ch : game.chains())
            if (ch.id == b.chain) chain = &ch;
        REQUIRE(chain);
        CHECK(chain->source == "assets:/data/quests/biomes.json");
        REQUIRE(chain->quests.size() == 4);
        int previous = 0;
        for (size_t i = 0; i < chain->quests.size(); ++i)
        {
            const QuestDef* q = game.find(chain->quests[i]);
            REQUIRE(q);
            CAPTURE(q->id);
            CHECK(q->giver.is(QuestSourceKind::Npc, b.giver));
            REQUIRE(q->turnIn);
            CHECK(q->turnIn->is(QuestSourceKind::Npc, b.giver));
            CHECK(q->level > previous);
            previous = q->level;
            CHECK(q->prerequisites == (i == 0 ? std::vector<std::string>{} : std::vector<std::string>{chain->quests[i - 1]}));
            CHECK(!q->reward.reputation.empty());
            for (const auto& o : q->objectives)
                if (o.kind == ObjectiveKind::Kill) CHECK(c.combat.creature(o.target));
        }
        lowest = std::min(lowest, game.find(chain->quests.front())->level);
        highest = std::max(highest, previous);

        // The last chapter: kill the foe the lair script summons, then pick a reward.
        const QuestDef* last = game.find(chain->quests.back());
        REQUIRE(last->objectives.size() == 1);
        CHECK(last->objectives[0].kind == ObjectiveKind::Kill);
        CHECK(last->reward.chooseOne.size() == 3);
        const auto [foe, lairGiver] = lairOf(last->id);
        CHECK(foe == last->objectives[0].target);
        CHECK(lairGiver == b.giver);
        const CreatureDef* boss = c.combat.creature(foe);
        REQUIRE(boss);
        CHECK_FALSE(boss->npc);
        CHECK(boss->respawnSeconds == 0); // only the script brings it

        // The giver is an npc standing at an anchor in a part its biome's towns place.
        const CreatureDef* giver = c.combat.creature(b.giver);
        REQUIRE(giver);
        CHECK(giver->npc);
        const auto* part = c.stamps.find(b.part);
        REQUIRE(part);
        CHECK(std::any_of(part->meta.markers.begin(), part->meta.markers.end(), [&](const StampMarker& m)
        { return m.type == StampMarkerType::NpcAnchor && m.tag == b.giver; }));
        for (const char* t : b.towns)
        {
            const TownDef* town = nullptr;
            for (const auto& td : c.worldgen.towns.towns())
                if (td.id == t) town = &td;
            REQUIRE(town);
            CHECK(std::find(town->biomes.begin(), town->biomes.end(), b.biome) != town->biomes.end());
            CHECK_MESSAGE(town->paramsJson.find("\"" + std::string(b.part) + "\"") != std::string::npos, t << " places " << b.part);
        }

        // Every creature a chapter asks to kill roams that biome, except the summoned foe.
        const BiomeDef* biome = nullptr;
        for (const auto& bd : c.worldgen.biomes)
            if (bd.name == b.biome) biome = &bd;
        REQUIRE(biome);
        for (const auto& id : chain->quests)
            for (const auto& o : game.find(id)->objectives)
                if (o.kind == ObjectiveKind::Kill && o.target != foe)
                    CHECK_MESSAGE(std::any_of(biome->surfaceMobs.begin(), biome->surfaceMobs.end(), [&](const BiomeMob& m)
                    { return m.creature == o.target; }),
                        o.target << " roams " << b.biome);
    }
    // From the starting levels to the cap.
    CHECK(lowest == 1);
    CHECK(highest >= 19);

    // The crypt's lead-ins: the Mages Guild sends you down, the Temple sends you to the Warden.
    const QuestDef* whispers = game.find("whispers_of_the_warden");
    const QuestDef* fall = game.find("the_wardens_fall");
    REQUIRE(whispers);
    REQUIRE(fall);
    CHECK(whispers->giver.is(QuestSourceKind::Org, "mages_guild"));
    CHECK(std::any_of(whispers->objectives.begin(), whispers->objectives.end(), [](const QuestObjective& o)
    { return o.kind == ObjectiveKind::Script && o.target == "enter_crypt"; }));
    CHECK(fall->giver.is(QuestSourceKind::Org, "temple"));
    CHECK(fall->objectives[0].target == "bone_warden");
    size_t chapter = 0;
    REQUIRE(game.chainOf("the_wardens_fall", &chapter));
    CHECK(chapter == 2);

    // A rumor leads to each chain and to the crypt.
    for (const char* q : {"wolves_in_the_wheat", "tracks_in_the_moss", "archers_in_the_heather", "raiders_of_the_dunes", "frost_wolves",
             "reavers_at_the_gate", "whispers_of_the_warden"})
        CHECK_MESSAGE(std::any_of(c.rumors.rumors().begin(), c.rumors.rumors().end(), [&](const RumorDef& r)
        { return r.leadQuest == q; }),
            q);
}
