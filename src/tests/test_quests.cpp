// Quests (docs/QUESTS.md): definitions and their checks, the quest log's rules and save format,
// and the two quest messages.
#include <doctest.h>

#include "bq/game/GameContent.h"
#include "bq/net/QuestMessages.h"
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
    if (errors.empty()) db.validate(&content().items, &content().combat, &content().blockRegistry, errors);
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
    CHECK(check(quest(R"("giver":{"npc":"town_guard"},"turn_in":{"creature":"wolf"},"objectives":[{"kill":"wolf"}])")).find("npc or a block") != std::string::npos);
    CHECK(check(quest(R"("giver":{"npc":"town_guard"},"objectives":[{"kill":"town_guard"}])")).find("is an npc") != std::string::npos);
    CHECK(check(quest(R"("giver":{"npc":"town_guard"},"objectives":[{"talk":"wolf"}])")).find("isn't an npc") != std::string::npos);
    CHECK(check(quest(R"("giver":{"npc":"town_guard"},"objectives":[{"kill":"wolf","gather":"coal"}])")).find("objective") != std::string::npos);
    CHECK(check(quest(R"("giver":{"npc":"town_guard"},"objectives":[{"kill":"wolf","count":0}])")).find("objective") != std::string::npos);
    CHECK(check(quest(R"("giver":{"npc":"town_guard"},"objectives":[{"gather":"no_such_item"}])")).find("unknown item") != std::string::npos);
    CHECK(check(quest(R"("giver":{"npc":"town_guard"},"requires":["nope"],"objectives":[{"kill":"wolf"}])")).find("unknown quest") != std::string::npos);
    CHECK(check(quest(R"("giver":{"npc":"town_guard"})")).find("turn_in") != std::string::npos); // nothing to do, nowhere to go
    CHECK(check(quest(R"("giver":{"npc":"town_guard"},"objectives":[{"kill":"wolf"}],"rewards":{"items":[{"item":"nope"}]})")).find("reward") != std::string::npos);
    CHECK(check(R"({"quests":[{"id":"a","giver":{"npc":"town_guard"},"objectives":[{"kill":"wolf"}]},
                              {"id":"a","giver":{"npc":"town_guard"},"objectives":[{"kill":"wolf"}]}]})").find("twice") != std::string::npos);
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
