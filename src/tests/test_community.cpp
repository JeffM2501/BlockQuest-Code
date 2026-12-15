// Stage 12 (docs/stages/STAGE_12.md): community. Milestone 1: friends and ignore lists
// (docs/SOCIAL.md#friends-and-ignore): the message, the save (schema v8), and over real ENet the
// commands, login and logout notices, ignore filtering on every channel and invite, and a restart.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/net/SocialMessages.h"
#include "bq/persist/CharacterStore.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <string>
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
    std::filesystem::path dataDir;

    Harness(u16 p, std::filesystem::path dir) : port(p), dataDir(std::move(dir))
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
        cfg.vfs = &assets.vfs;
        cfg.dataDir = dataDir;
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
    void drop(sim::BotClient& b)
    {
        std::erase_if(bots, [&](const auto& p)
        { return p.get() == &b; });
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
    void settle(double s)
    {
        pumpUntil(s, []
        { return false; });
    }
    net::ActionResult act(sim::BotClient& b, net::ActionKind kind, std::vector<i32> ints = {}, std::vector<std::string> strs = {})
    {
        const u32 id = b.sendAction(kind, std::move(ints), std::move(strs));
        REQUIRE(pumpUntil(5.0, [&]
        { return b.result(id).has_value(); }));
        settle(0.2);
        return *b.result(id);
    }
    bool ready(sim::BotClient& b)
    {
        return pumpUntil(20.0, [&]
        { return b.connected() && b.character() && b.friendsStates() > 0; });
    }
};

size_t count(const sim::BotClient& b, net::ChatChannel ch, const std::string& text)
{
    size_t n = 0;
    for (const auto& m : b.chat()) n += m.channel == ch && m.text.find(text) != std::string::npos ? 1 : 0;
    return n;
}

const net::FriendsState::Friend* friendNamed(const sim::BotClient& b, const std::string& name)
{
    for (const auto& f : b.friends().friends)
        if (f.name == name) return &f;
    return nullptr;
}

} // namespace

TEST_CASE("Friends and ignore: FriendsState round trips and garbage, the schema v8 save (Stage 12 milestone 1)")
{
    net::FriendsState m;
    m.friends = {{"Alice", true, 12}, {"Bob", false, 0}};
    m.ignores = {"Mallory"};
    auto d = net::decodeFriendsState(net::encode(m));
    REQUIRE(d);
    REQUIRE(d->friends.size() == 2);
    CHECK(d->friends[0].name == "Alice");
    CHECK(d->friends[0].online);
    CHECK(d->friends[0].level == 12);
    CHECK_FALSE(d->friends[1].online);
    CHECK(d->ignores == std::vector<std::string>{"Mallory"});
    CHECK(net::decodeFriendsState(net::encode(net::FriendsState{}))); // empty lists are fine

    auto cut = net::encode(m);
    cut.pop_back();
    CHECK_FALSE(net::decodeFriendsState(cut));
    auto extra = net::encode(m);
    extra.push_back(0);
    CHECK_FALSE(net::decodeFriendsState(extra));
    auto badOnline = net::encode(m); // type, count, then "Alice" (u16 length + 5 bytes), then the online flag
    badOnline[1 + 1 + 2 + 5] = 2;
    CHECK_FALSE(net::decodeFriendsState(badOnline));
    net::FriendsState offlineWithLevel;
    offlineWithLevel.friends = {{"Bob", false, 0}};
    auto lvl = net::encode(offlineWithLevel);
    lvl[1 + 1 + 2 + 3 + 1] = 5; // an offline friend has no level
    CHECK_FALSE(net::decodeFriendsState(lvl));
    net::FriendsState unnamed;
    unnamed.ignores = {""};
    CHECK_FALSE(net::decodeFriendsState(net::encode(unnamed)));

    // The save: friends and ignores per account, in the order added; a v7 file upgrades.
    persist::Database db;
    REQUIRE(db.open(":memory:"));
    REQUIRE(persist::store::migrate(db));
    CHECK(db.userVersion() == 8);
    CHECK(persist::kGameSchemaVersion == 8);
    REQUIRE(persist::store::upsertAccount(db, {"hero", "Hero", "", "", 0, 0}));
    persist::CharacterRecord rec;
    rec.friends = {"zed", "amy", "bob"}; // not alphabetical: order kept
    rec.ignores = {"troll"};
    persist::store::SaveRow row{"hero", rec, false};
    REQUIRE(persist::store::saveCharacters(db, std::span(&row, 1)));
    auto back = persist::store::loadCharacter(db, "hero");
    REQUIRE(back);
    CHECK(back->friends == rec.friends);
    CHECK(back->ignores == rec.ignores);
    row.character.friends = {"amy"};
    row.character.ignores.clear();
    REQUIRE(persist::store::saveCharacters(db, std::span(&row, 1)));
    back = persist::store::loadCharacter(db, "hero");
    REQUIRE(back);
    CHECK(back->friends == std::vector<std::string>{"amy"});
    CHECK(back->ignores.empty());

    persist::Database old;
    REQUIRE(old.open(":memory:"));
    REQUIRE(persist::store::migrate(old));
    REQUIRE(old.exec("DROP TABLE friends; DROP TABLE ignores;"));
    REQUIRE(old.setUserVersion(7));
    REQUIRE(persist::store::migrate(old));
    CHECK(old.userVersion() == 8);
    REQUIRE(persist::store::upsertAccount(old, {"hero", "Hero", "", "", 0, 0}));
    REQUIRE(persist::store::saveCharacters(old, std::span(&row, 1)));
    CHECK(persist::store::loadCharacter(old, "hero")->friends == std::vector<std::string>{"amy"});
}

TEST_CASE("Friends and ignore over the network: notices, filtering every channel and invite, a restart (Stage 12 milestone 1)")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_friends";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    {
        Harness h(27316, dir);
        auto* alice = &h.addBot("Alice", {0.5f, 0.5f});
        auto* bob = &h.addBot("Bob", {2.5f, 0.5f});
        auto* troll = &h.addBot("Troll", {4.5f, 0.5f});
        REQUIRE(h.ready(*alice));
        REQUIRE(h.ready(*bob));
        REQUIRE(h.ready(*troll));
        CHECK(alice->friends().friends.empty());
        CHECK(alice->friends().ignores.empty());

        // Refusals.
        CHECK_FALSE(h.act(*alice, net::ActionKind::FriendAdd, {}, {""}).ok);
        CHECK_FALSE(h.act(*alice, net::ActionKind::FriendAdd, {}, {"alice"}).ok); // yourself, any case
        CHECK_FALSE(h.act(*alice, net::ActionKind::IgnoreAdd, {}, {"Alice"}).ok);
        auto r = h.act(*alice, net::ActionKind::FriendAdd, {}, {"Nobody"});
        CHECK_FALSE(r.ok);
        CHECK(r.message.find("Nobody") != std::string::npos);
        CHECK_FALSE(h.act(*alice, net::ActionKind::FriendRemove, {}, {"Bob"}).ok); // not on the list
        CHECK_FALSE(h.act(*alice, net::ActionKind::IgnoreRemove, {}, {"Bob"}).ok);

        // Alice adds Bob (by any case): the list shows him online, with his level.
        r = h.act(*alice, net::ActionKind::FriendAdd, {}, {"bob"});
        REQUIRE(r.ok);
        CHECK(r.message == "Bob is now your friend (online)");
        REQUIRE(h.pumpUntil(5.0, [&]
        { return friendNamed(*alice, "Bob") != nullptr; }));
        CHECK(friendNamed(*alice, "Bob")->online);
        CHECK(friendNamed(*alice, "Bob")->level >= 1);
        CHECK_FALSE(h.act(*alice, net::ActionKind::FriendAdd, {}, {"Bob"}).ok); // already
        CHECK(bob->friends().friends.empty()); // a watch list: Bob's own list doesn't change

        // Bob logs out and back in: Alice hears both, and her list follows.
        h.drop(*bob);
        REQUIRE(h.pumpUntil(5.0, [&]
        { return count(*alice, net::ChatChannel::System, "Bob has gone offline.") == 1; }));
        REQUIRE(h.pumpUntil(5.0, [&]
        { return friendNamed(*alice, "Bob") && !friendNamed(*alice, "Bob")->online; }));
        CHECK(count(*troll, net::ChatChannel::System, "Bob has gone offline.") == 0); // not Troll's friend
        bob = &h.addBot("Bob", {2.5f, 0.5f});
        REQUIRE(h.ready(*bob));
        REQUIRE(h.pumpUntil(5.0, [&]
        { return count(*alice, net::ChatChannel::System, "Bob is online.") == 1; }));
        REQUIRE(h.pumpUntil(5.0, [&]
        { return friendNamed(*alice, "Bob") && friendNamed(*alice, "Bob")->online; }));

        // Alice ignores Troll: nothing Troll says reaches her; others still hear it.
        r = h.act(*alice, net::ActionKind::IgnoreAdd, {}, {"TROLL"});
        REQUIRE(r.ok);
        CHECK(r.message == "You are now ignoring Troll");
        REQUIRE(h.pumpUntil(5.0, [&]
        { return alice->friends().ignores == std::vector<std::string>{"Troll"}; }));
        troll->sendChat(net::ChatChannel::Say, "say from troll");
        troll->sendChat(net::ChatChannel::World, "world from troll");
        troll->sendChat(net::ChatChannel::Whisper, "whisper from troll", "Alice");
        bob->sendChat(net::ChatChannel::Say, "say from bob");
        REQUIRE(h.pumpUntil(5.0, [&]
        { return count(*bob, net::ChatChannel::World, "world from troll") == 1 && count(*alice, net::ChatChannel::Say, "say from bob") == 1; }));
        CHECK(count(*bob, net::ChatChannel::Say, "say from troll") == 1);
        CHECK(count(*alice, net::ChatChannel::Say, "say from troll") == 0);
        CHECK(count(*alice, net::ChatChannel::World, "world from troll") == 0);
        CHECK(count(*alice, net::ChatChannel::Whisper, "whisper from troll") == 0);
        CHECK(h.pumpUntil(3.0, [&]
        { return count(*troll, net::ChatChannel::System, "Alice isn't accepting whispers.") == 1; }));
        CHECK(count(*troll, net::ChatChannel::Whisper, "whisper from troll") == 0); // no echo either
        // The other way round is fine: Alice can still talk to Troll.
        alice->sendChat(net::ChatChannel::Whisper, "hello troll", "Troll");
        CHECK(h.pumpUntil(3.0, [&]
        { return count(*troll, net::ChatChannel::Whisper, "hello troll") == 1; }));

        // Invites from Troll are refused as if declined: party, duel, trade. Alice sees nothing.
        r = h.act(*troll, net::ActionKind::PartyInvite, {}, {"Alice"});
        CHECK(r.ok);
        CHECK(h.pumpUntil(3.0, [&]
        { return count(*troll, net::ChatChannel::System, "Alice declined your invite.") == 1; }));
        CHECK_FALSE(alice->partyInvite());
        r = h.act(*troll, net::ActionKind::DuelRequest, {}, {"Alice"});
        CHECK(r.ok);
        CHECK(h.pumpUntil(3.0, [&]
        { return count(*troll, net::ChatChannel::System, "Alice declined the duel.") == 1; }));
        CHECK(alice->duel().phase == net::DuelPhase::None);
        r = h.act(*troll, net::ActionKind::TradeRequest, {}, {"Alice"});
        CHECK(r.ok);
        CHECK(h.pumpUntil(3.0, [&]
        { return count(*troll, net::ChatChannel::System, "Alice declined.") == 1; }));
        CHECK(count(*alice, net::ChatChannel::System, "wants to trade") == 0);
        // Bob's invites still reach her.
        REQUIRE(h.act(*bob, net::ActionKind::PartyInvite, {}, {"Alice"}).ok);
        CHECK(h.pumpUntil(3.0, [&]
        { return alice->partyInvite().has_value(); }));
        REQUIRE(h.act(*alice, net::ActionKind::PartyRespond, {1}).ok);
        REQUIRE(h.pumpUntil(5.0, [&]
        { return alice->party() && alice->party()->partyId != 0; }));
        // Party chat: an ignored party member's lines don't reach Alice, the rest of the party hears them.
        REQUIRE(h.act(*bob, net::ActionKind::PartyInvite, {}, {"Troll"}).ok);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return troll->partyInvite().has_value(); }));
        REQUIRE(h.act(*troll, net::ActionKind::PartyRespond, {1}).ok);
        REQUIRE(h.pumpUntil(5.0, [&]
        { return troll->party() && troll->party()->partyId != 0; }));
        troll->sendChat(net::ChatChannel::Party, "party from troll");
        REQUIRE(h.pumpUntil(5.0, [&]
        { return count(*bob, net::ChatChannel::Party, "party from troll") == 1; }));
        h.settle(0.3);
        CHECK(count(*alice, net::ChatChannel::Party, "party from troll") == 0);

        // Friending someone takes them off the ignore list, and the other way round.
        REQUIRE(h.act(*alice, net::ActionKind::IgnoreAdd, {}, {"Bob"}).ok);
        REQUIRE(h.pumpUntil(5.0, [&]
        { return friendNamed(*alice, "Bob") == nullptr && alice->friends().ignores.size() == 2; }));
        REQUIRE(h.act(*alice, net::ActionKind::FriendAdd, {}, {"Bob"}).ok);
        REQUIRE(h.pumpUntil(5.0, [&]
        { return friendNamed(*alice, "Bob") != nullptr && alice->friends().ignores.size() == 1; }));
        // An offline account can be added; the reply doesn't say online.
        h.drop(*troll);
        REQUIRE(h.pumpUntil(5.0, [&]
        { return h.server->playerCount() == 2; }));
        r = h.act(*alice, net::ActionKind::FriendAdd, {}, {"Troll"});
        REQUIRE(r.ok);
        CHECK(r.message == "Troll is now your friend");
        REQUIRE(h.pumpUntil(5.0, [&]
        { return friendNamed(*alice, "Troll") && !friendNamed(*alice, "Troll")->online && alice->friends().ignores.empty(); }));
        REQUIRE(h.act(*alice, net::ActionKind::FriendRemove, {}, {"troll"}).ok);
        REQUIRE(h.act(*alice, net::ActionKind::IgnoreAdd, {}, {"Troll"}).ok);
        REQUIRE(h.pumpUntil(5.0, [&]
        { return alice->friends().friends.size() == 1 && alice->friends().ignores.size() == 1; }));

        // A restart keeps both lists.
        h.restart();
        alice = &h.addBot("Alice", {0.5f, 0.5f});
        REQUIRE(h.ready(*alice));
        REQUIRE(alice->friends().friends.size() == 1);
        CHECK(alice->friends().friends[0].name == "Bob");
        CHECK_FALSE(alice->friends().friends[0].online);
        CHECK(alice->friends().ignores == std::vector<std::string>{"Troll"});
        troll = &h.addBot("Troll", {4.5f, 0.5f});
        REQUIRE(h.ready(*troll));
        troll->sendChat(net::ChatChannel::World, "still ignored");
        h.settle(1.0);
        CHECK(count(*alice, net::ChatChannel::World, "still ignored") == 0);
        CHECK(count(*alice, net::ChatChannel::System, "Troll is online.") == 0); // not a friend
    }
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Who: WhoList round trips and garbage, and over the network the filters and the rate limit (Stage 12 milestone 2)")
{
    net::WhoList m;
    m.total = 70;
    m.rows = {{"Alice", 12, "mage", "Heatherworth", "OAK"}, {"Bob", 1, "", "Plains", ""}};
    auto d = net::decodeWhoList(net::encode(m));
    REQUIRE(d);
    CHECK(d->total == 70);
    REQUIRE(d->rows.size() == 2);
    CHECK(d->rows[0].tag == "OAK");
    CHECK(d->rows[0].where == "Heatherworth");
    CHECK(d->rows[1].cls.empty());
    auto cut = net::encode(m);
    cut.pop_back();
    CHECK_FALSE(net::decodeWhoList(cut));
    net::WhoList few; // a total below the rows sent is refused; the encoder raises it
    few.rows = {{"Alice", 3, "", "", ""}};
    auto raised = net::decodeWhoList(net::encode(few));
    REQUIRE(raised);
    CHECK(raised->total == 1);
    auto bad = net::encode(few);
    bad[1] = 0; // total 0 with one row
    bad[2] = 0;
    CHECK_FALSE(net::decodeWhoList(bad));
    net::WhoList many;
    many.total = 60;
    for (int i = 0; i < 60; ++i) many.rows.push_back({std::format("P{}", i), 1, "", "", ""});
    auto capped = net::decodeWhoList(net::encode(many));
    REQUIRE(capped);
    CHECK(capped->rows.size() == net::kMaxWhoRows);
    CHECK(capped->total == 60);

    const auto dir = std::filesystem::temp_directory_path() / "bq_test_who";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    {
        Harness h(27317, dir);
        auto& ann = h.addBot("Annika", {0.5f, 0.5f});
        auto& ben = h.addBot("Benedikt", {2.5f, 0.5f});
        auto& anton = h.addBot("Anton", {4.5f, 0.5f});
        REQUIRE(h.ready(ann));
        REQUIRE(h.ready(ben));
        REQUIRE(h.ready(anton));
        REQUIRE(h.act(ben, net::ActionKind::ChooseClass, {}, {"mage"}).ok);
        REQUIRE(h.act(ben, net::ActionKind::SetLevel, {10}).ok);

        auto ask = [&](std::vector<i32> levels, std::vector<std::string> strs)
        {
            h.settle(1.05); // one query a second
            const int before = ann.whoLists();
            auto r = h.act(ann, net::ActionKind::WhoQuery, std::move(levels), std::move(strs));
            REQUIRE(r.ok);
            REQUIRE(h.pumpUntil(5.0, [&]
            { return ann.whoLists() > before; }));
            std::vector<std::string> names;
            for (const auto& row : ann.who().rows) names.push_back(row.name);
            return names;
        };
        // Everyone, by name; each row says where they are and their level.
        CHECK(ask({0, 0}, {"", "", ""}) == std::vector<std::string>{"Annika", "Anton", "Benedikt"});
        CHECK(ann.who().total == 3);
        for (const auto& row : ann.who().rows)
        {
            CHECK_FALSE(row.where.empty());
            CHECK(row.level == (row.name == "Benedikt" ? 10 : 1));
        }
        // Part of a name, any case; a level; a range; a class nobody has.
        CHECK(ask({0, 0}, {"AN", "", ""}) == std::vector<std::string>{"Annika", "Anton"});
        CHECK(ask({10, 10}, {"", "", ""}) == std::vector<std::string>{"Benedikt"});
        CHECK(ask({2, 20}, {"", "", ""}) == std::vector<std::string>{"Benedikt"});
        CHECK(ask({0, 0}, {"", "MAGE", ""}) == std::vector<std::string>{"Benedikt"}); // a class, any case
        CHECK(ann.who().rows[0].cls == "mage");
        CHECK(ask({0, 0}, {"", "healer", ""}).empty());
        CHECK(ann.who().total == 0);
        // Asking again at once is refused.
        h.settle(1.05);
        REQUIRE(h.act(ann, net::ActionKind::WhoQuery, {0, 0}, {"", "", ""}).ok);
        CHECK_FALSE(h.act(ann, net::ActionKind::WhoQuery, {0, 0}, {"", "", ""}).ok);
    }
    std::filesystem::remove_all(dir, ec);
}
