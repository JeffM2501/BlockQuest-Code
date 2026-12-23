// Stage 12 (docs/stages/STAGE_12.md): community. Milestone 1: friends and ignore lists
// (milestone 2: /who; milestones 3-4: mail and mailboxes, docs/SOCIAL.md#mail; milestone 5:
// companies, docs/SOCIAL.md#companies)
// (docs/SOCIAL.md#friends-and-ignore): the message, the save (schema v8), and over real ENet the
// commands, login and logout notices, ignore filtering on every channel and invite, and a restart.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/game/WorldGuilds.h"
#include "bq/script/ScriptHost.h"
#include "bq/net/SocialMessages.h"
#include "bq/persist/CharacterStore.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"

#include <sol/sol.hpp>

#include <algorithm>
#include <cmath>
#include <ctime>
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

    bool community = false; // milestone 13: --community-load

    Harness(u16 p, std::filesystem::path dir, bool communityLoad = false) : port(p), dataDir(std::move(dir)), community(communityLoad)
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
        cfg.starterKit = {ItemStack{"oak_log", "", 20}}; // something to mail
        cfg.communityLoad = community;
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
    CHECK(db.userVersion() == persist::kGameSchemaVersion);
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
    CHECK(old.userVersion() == persist::kGameSchemaVersion);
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

TEST_CASE("Mail: MailSend and MailState round trips and garbage, and the schema v9 save (Stage 12 milestone 3)")
{
    net::MailSend s;
    s.requestId = 7;
    s.to = "Bob";
    s.subject = "Logs";
    s.body = std::string(net::kMailBodyMax, 'x');
    s.gold = 250;
    s.items = {{3, 0}, {5, 12}};
    auto sd = net::decodeMailSend(net::encode(s));
    REQUIRE(sd);
    CHECK(sd->requestId == 7);
    CHECK(sd->to == "Bob");
    CHECK(sd->body.size() == net::kMailBodyMax);
    CHECK(sd->gold == 250);
    REQUIRE(sd->items.size() == 2);
    CHECK(sd->items[1] == std::pair<u8, u32>{5, 12});
    auto cut = net::encode(s);
    cut.pop_back();
    CHECK_FALSE(net::decodeMailSend(cut));

    net::MailState st;
    GearInstance g;
    g.uid = 424242;
    g.gear = "sword";
    g.durability = 60;
    st.letters.push_back({9, "Alice", "Hi", "Body", 100, {ItemStack{"oak_log", "", 5}, g}, net::MailState::kRead, 3600});
    st.letters.push_back({8, "", "From the post", "", 0, {}, net::MailState::kReturned, 0});
    auto md = net::decodeMailState(net::encode(st));
    REQUIRE(md);
    REQUIRE(md->letters.size() == 2);
    CHECK(md->letters[0].items.size() == 2);
    CHECK(std::get<GearInstance>(md->letters[0].items[1]).uid == 424242);
    CHECK(md->letters[0].expiresIn == 3600);
    CHECK(md->letters[1].flags == net::MailState::kReturned);
    auto badFlags = net::encode(st);
    badFlags[badFlags.size() - 5] = 7; // the last letter's flags
    CHECK_FALSE(net::decodeMailState(badFlags));
    st.letters[1].gold = net::kMailGoldMax + 1;
    CHECK_FALSE(net::decodeMailState(net::encode(st)));

    // The save: letters and what they carry, in one transaction with the characters; gear in
    // the mail counts for the next gear uid; an erase removes the items too.
    persist::Database db;
    REQUIRE(db.open(":memory:"));
    REQUIRE(persist::store::migrate(db));
    CHECK(persist::kGameSchemaVersion >= 9);
    persist::MailRecord m;
    m.id = 3;
    m.to = "bob";
    m.from = "alice";
    m.fromName = "Alice";
    m.subject = "Logs";
    m.body = "For the fire";
    m.gold = 99;
    m.items = {ItemStack{"oak_log", "", 5}, g};
    m.sentAt = 1700000000;
    persist::MailOp op{false, m};
    REQUIRE(persist::store::saveCharacters(db, {}, std::span(&op, 1)));
    auto back = persist::store::loadMail(db);
    REQUIRE(back.size() == 1);
    CHECK(back[0].to == "bob");
    CHECK(back[0].fromName == "Alice");
    CHECK(back[0].gold == 99);
    CHECK(back[0].sentAt == 1700000000);
    REQUIRE(back[0].items.size() == 2);
    CHECK(std::get<ItemStack>(back[0].items[0]).count == 5);
    CHECK(std::get<GearInstance>(back[0].items[1]).durability == 60);
    CHECK(persist::store::maxGearUid(db) == 424242);
    op.rec.items.clear(); // taken
    op.rec.read = true;
    REQUIRE(persist::store::saveCharacters(db, {}, std::span(&op, 1)));
    back = persist::store::loadMail(db);
    REQUIRE(back.size() == 1);
    CHECK(back[0].items.empty());
    CHECK(back[0].read);
    op.erase = true;
    REQUIRE(persist::store::saveCharacters(db, {}, std::span(&op, 1)));
    CHECK(persist::store::loadMail(db).empty());
}

TEST_CASE("Mail over the network: the mailbox, postage, attachments, taking, returning, expiry, offline delivery and a restart (Stage 12 milestones 3-4)")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_mail";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    Harness h(27318, dir);
    auto& ann = h.addBot("Mailer", {0.5f, 0.5f});
    auto& bob = h.addBot("Postie", {2.5f, 0.5f});
    REQUIRE(h.ready(ann));
    REQUIRE(h.ready(bob));
    auto send = [&](sim::BotClient& b, net::MailSend m)
    {
        const u32 id = b.sendMail(std::move(m));
        REQUIRE(h.pumpUntil(5.0, [&]
        { return b.result(id).has_value(); }));
        h.settle(0.2);
        return *b.result(id);
    };
    auto letter = [](const char* to, const char* subject, u32 gold = 0, std::vector<std::pair<u8, u32>> items = {})
    {
        net::MailSend m;
        m.to = to;
        m.subject = subject;
        m.body = "Dear friend,\nhello.";
        m.gold = gold;
        m.items = std::move(items);
        return m;
    };

    // No mailbox near: nothing can be sent (milestone 4). Then one between the two of them.
    CHECK(send(ann, letter("Postie", "Hi")).message == "Find a mailbox: every town has one");
    const auto box = h.content->blockRegistry.find("mailbox");
    REQUIRE(box);
    const glm::vec3 me = h.server->combatantOf(ann.entityId())->position;
    const glm::ivec3 boxAt{static_cast<i32>(std::floor(me.x)) + 1, static_cast<i32>(std::floor(me.y + 0.5f)), static_cast<i32>(std::floor(me.z)) + 2};
    REQUIRE(h.pumpUntil(3.0, [&]
    { return h.server->debugSetVoxel(sim::GameServer::kOverworld, boxAt, Voxel::make(*box)); }));

    // Refusals before anything moves: postage, nobody, yourself, too much gold, a bad slot.
    CHECK(ann.gold() == 0);
    CHECK(send(ann, letter("Postie", "Hi")).message.find("Postage is 2 gold") != std::string::npos);
    h.server->debugGiveGold(ann.entityId(), 1000);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann.gold() == 1000; }));
    CHECK_FALSE(send(ann, letter("Nobody", "Hi")).ok);
    CHECK_FALSE(send(ann, letter("mailer", "Hi")).ok);
    CHECK_FALSE(send(ann, letter("Postie", "Hi", net::kMailGoldMax + 1)).ok);
    CHECK_FALSE(send(ann, letter("Postie", "Hi", 0, {{35, 0}})).ok); // an empty slot
    CHECK_FALSE(send(ann, letter("Postie", "Hi", 0, {{0, 0}, {0, 0}})).ok);
    CHECK_FALSE(send(ann, letter("Postie", "Hi", 2000)).ok);
    CHECK(ann.gold() == 1000);

    // A letter with gold and part of a stack: postage 2 + 1, both arrive at once.
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann.inventory().count("oak_log") >= 3; })); // the harness's starter kit
    const std::string what = "oak_log";
    int logs = -1;
    for (int i = 0; i < kInventorySlots && logs < 0; ++i)
        if (auto* s = std::get_if<ItemStack>(&ann.inventory().at(i)); s && s->item == what && s->count >= 3) logs = i;
    REQUIRE(logs >= 0);
    const u32 logsBefore = ann.inventory().count(what);
    const int bobStates = bob.mailStates();
    auto r = send(ann, letter("Postie", "Firewood", 100, {{static_cast<u8>(logs), 2}}));
    REQUIRE(r.ok);
    CHECK(r.message.find("3 gold postage") != std::string::npos);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann.gold() == 1000 - 103 && bob.mailStates() > bobStates; }));
    CHECK(ann.inventory().count(what) == logsBefore - 2);
    REQUIRE(bob.mail().letters.size() == 1);
    const auto first = bob.mail().letters[0];
    CHECK(first.from == "Mailer");
    CHECK(first.subject == "Firewood");
    CHECK(first.body == "Dear friend,\nhello.");
    CHECK(first.gold == 100);
    REQUIRE(first.items.size() == 1);
    CHECK(std::get<ItemStack>(first.items[0]).count == 2);
    CHECK(first.flags == 0);
    CHECK(first.expiresIn > 29u * 86400);
    CHECK(count(bob, net::ChatChannel::System, "New mail from Mailer: Firewood") == 1);

    // Reading, deleting (not while it carries anything), taking it all. Reading needs no mailbox;
    // taking does.
    REQUIRE(h.server->debugSetVoxel(sim::GameServer::kOverworld, boxAt, Voxel::air()));
    CHECK(h.act(bob, net::ActionKind::MailRead, {static_cast<i32>(first.id)}).ok);
    CHECK(h.act(bob, net::ActionKind::MailTake, {static_cast<i32>(first.id)}).message == "Find a mailbox: every town has one");
    REQUIRE(h.server->debugSetVoxel(sim::GameServer::kOverworld, boxAt, Voxel::make(*box)));
    REQUIRE(h.pumpUntil(3.0, [&]
    { return !bob.mail().letters.empty() && (bob.mail().letters[0].flags & net::MailState::kRead); }));
    CHECK_FALSE(h.act(bob, net::ActionKind::MailDelete, {static_cast<i32>(first.id)}).ok);
    CHECK_FALSE(h.act(ann, net::ActionKind::MailTake, {static_cast<i32>(first.id)}).ok); // not hers
    const u64 bobGold = bob.gold();
    const u32 bobLogs = bob.inventory().count(what);
    r = h.act(bob, net::ActionKind::MailTake, {static_cast<i32>(first.id)});
    REQUIRE(r.ok);
    CHECK(r.message == "Took 100 gold and 1 item");
    REQUIRE(h.pumpUntil(3.0, [&]
    { return bob.gold() == bobGold + 100 && bob.inventory().count(what) == bobLogs + 2; }));
    CHECK_FALSE(h.act(bob, net::ActionKind::MailTake, {static_cast<i32>(first.id)}).ok);
    const auto taken = h.server->auditRows({{}, "mail_taken"}); // Stage 16 milestone 9: once, with what it carried
    REQUIRE(taken.size() == 1);
    CHECK(h.server->auditText(taken[0]).find(" took 100 gold, ") != std::string::npos);
    const auto sentRows = h.server->auditRows({taken[0].target, "mail_sent"});
    REQUIRE_FALSE(sentRows.empty());
    CHECK(sentRows.back().target == taken[0].actor);
    CHECK(h.act(bob, net::ActionKind::MailDelete, {static_cast<i32>(first.id)}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return bob.mail().letters.empty(); }));

    // Returning: it goes back unread, marked returned, and can't go back again.
    r = send(ann, letter("Postie", "Gift", 50));
    REQUIRE(r.ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return bob.mail().letters.size() == 1; }));
    const u32 gift = bob.mail().letters[0].id;
    CHECK(h.act(bob, net::ActionKind::MailReturn, {static_cast<i32>(gift)}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return bob.mail().letters.empty() && ann.mail().letters.size() == 1; }));
    CHECK(ann.mail().letters[0].flags == net::MailState::kReturned);
    CHECK(ann.mail().letters[0].from == "Postie");
    CHECK(ann.mail().letters[0].gold == 50);
    CHECK_FALSE(h.act(ann, net::ActionKind::MailReturn, {static_cast<i32>(gift)}).ok);

    // Ignored senders can't mail; to someone offline it waits for their login.
    CHECK(h.act(bob, net::ActionKind::IgnoreAdd, {}, {"Mailer"}).ok);
    CHECK_FALSE(send(ann, letter("Postie", "Hello?")).ok);
    CHECK(h.act(bob, net::ActionKind::IgnoreRemove, {}, {"Mailer"}).ok);
    h.drop(bob);
    h.settle(0.5);
    r = send(ann, letter("Postie", "While you were out", 10));
    REQUIRE(r.ok);
    const u64 annGold = ann.gold();

    // A restart keeps every letter and what it carries; the login notice counts unread ones.
    h.server->flushPersistence();
    h.restart();
    auto& ann2 = h.addBot("Mailer", {0.5f, 0.5f});
    auto& bob2 = h.addBot("Postie", {2.5f, 0.5f});
    REQUIRE(h.ready(ann2));
    REQUIRE(h.ready(bob2));
    REQUIRE(h.pumpUntil(5.0, [&]
    { return bob2.mailStates() > 0 && ann2.mailStates() > 0; }));
    CHECK(ann2.gold() == annGold);
    REQUIRE(bob2.mail().letters.size() == 1);
    CHECK(bob2.mail().letters[0].subject == "While you were out");
    CHECK(bob2.mail().letters[0].gold == 10);
    REQUIRE(ann2.mail().letters.size() == 1);
    CHECK(ann2.mail().letters[0].gold == 50);
    CHECK(count(bob2, net::ChatChannel::System, "You have 1 unread letter at the mailbox.") == 1);
    CHECK(count(ann2, net::ChatChannel::System, "1 letter came back to you unclaimed.") == 1);

    // 30 days on: Postie's unclaimed letter goes back to Mailer; Mailer's returned one is deleted.
    h.server->ageMail(30LL * 24 * 3600);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return bob2.mail().letters.empty() && ann2.mail().letters.size() == 1 && ann2.mail().letters[0].gold == 10; }));
    CHECK(ann2.mail().letters[0].flags == net::MailState::kReturned);
    h.server->ageMail(30LL * 24 * 3600);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann2.mail().letters.empty(); }));
    h.bots.clear();
    h.server->shutdown();
    h.server.reset();
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Companies: CompanyState and CompanyInvite round trips and garbage, name and tag rules, the schema v10 save (Stage 12 milestone 5)")
{
    net::CompanyState s;
    s.id = 4;
    s.name = "Iron Lanterns";
    s.tag = "LAMP";
    s.rank = net::CompanyRank::Officer;
    s.members = {{"Founder", net::CompanyRank::Leader, true, 12, 30, "Keeps the lamps lit"}, {"Joiner", net::CompanyRank::Initiate, false, 0, 0, ""}};
    auto d = net::decodeCompanyState(net::encode(s));
    REQUIRE(d);
    CHECK(d->id == 4);
    CHECK(d->tag == "LAMP");
    CHECK(d->rank == net::CompanyRank::Officer);
    REQUIRE(d->members.size() == 2);
    CHECK(d->members[0].online);
    CHECK(d->members[0].level == 12);
    CHECK(d->members[0].days == 30);
    CHECK(d->members[0].note == "Keeps the lamps lit");
    CHECK(d->members[1].rank == net::CompanyRank::Initiate);
    auto cut = net::encode(s);
    cut.pop_back();
    CHECK_FALSE(net::decodeCompanyState(cut));
    net::CompanyState none; // a charter form: no company, a registrar and the price
    none.registrar = 9;
    none.charterCost = 100;
    d = net::decodeCompanyState(net::encode(none));
    REQUIRE(d);
    CHECK(d->id == 0);
    CHECK(d->registrar == 9);
    CHECK(d->charterCost == 100);
    none.members = s.members; // members without a company: garbage
    CHECK_FALSE(net::decodeCompanyState(net::encode(none)));
    s.members[1].rank = static_cast<net::CompanyRank>(9); // no such rank
    CHECK_FALSE(net::decodeCompanyState(net::encode(s)));

    const net::CompanyInvite inv{"Founder", "Iron Lanterns", "LAMP"};
    auto id = net::decodeCompanyInvite(net::encode(inv));
    REQUIRE(id);
    CHECK(id->company == "Iron Lanterns");
    CHECK_FALSE(net::decodeCompanyInvite(net::encode(net::CompanyInvite{"", "X", "Y"})));

    CHECK(net::companyNameProblem("Iron Lanterns").empty());
    CHECK(net::companyNameProblem("Smith's Hammer").empty());
    CHECK_FALSE(net::companyNameProblem("Ab").empty());
    CHECK_FALSE(net::companyNameProblem(std::string(25, 'a')).empty());
    CHECK_FALSE(net::companyNameProblem("Iron  Lanterns").empty());
    CHECK_FALSE(net::companyNameProblem(" Iron").empty());
    CHECK_FALSE(net::companyNameProblem("Iron Lanterns 2").empty());
    CHECK_FALSE(net::companyNameProblem("'Tis").empty());
    CHECK(net::companyTagProblem("LAMP").empty());
    CHECK(net::companyTagProblem("ab").empty());
    CHECK_FALSE(net::companyTagProblem("A").empty());
    CHECK_FALSE(net::companyTagProblem("LAMPS").empty());
    CHECK_FALSE(net::companyTagProblem("L4").empty());

    // The save: a company and its members in join order; a change replaces the members; an
    // erase removes both.
    persist::Database db;
    REQUIRE(db.open(":memory:"));
    REQUIRE(persist::store::migrate(db));
    CHECK(persist::kGameSchemaVersion >= 10);
    persist::CompanyRecord c;
    c.id = 2;
    c.name = "Iron Lanterns";
    c.tag = "LAMP";
    c.founded = 1700000000;
    c.members = {{"founder", "Founder", 0, 1700000000}, {"joiner", "Joiner", 3, 1700000500}};
    persist::CompanyOp op{false, c};
    REQUIRE(persist::store::saveCharacters(db, {}, {}, std::span(&op, 1)));
    auto back = persist::store::loadCompanies(db);
    REQUIRE(back.size() == 1);
    CHECK(back[0].name == "Iron Lanterns");
    CHECK(back[0].founded == 1700000000);
    REQUIRE(back[0].members.size() == 2);
    CHECK(back[0].members[1].account == "joiner");
    CHECK(back[0].members[1].rank == 3);
    CHECK(back[0].members[1].joined == 1700000500);
    op.rec.members.erase(op.rec.members.begin()); // the founder left; the joiner leads
    op.rec.members[0].rank = 0;
    REQUIRE(persist::store::saveCharacters(db, {}, {}, std::span(&op, 1)));
    back = persist::store::loadCompanies(db);
    REQUIRE(back.size() == 1);
    REQUIRE(back[0].members.size() == 1);
    CHECK(back[0].members[0].rank == 0);
    op.erase = true;
    REQUIRE(persist::store::saveCharacters(db, {}, {}, std::span(&op, 1)));
    CHECK(persist::store::loadCompanies(db).empty());
}

TEST_CASE("Companies over the network: a charter at the guildmaster, invites, ranks, kicking, a restart, succession and disbanding (Stage 12 milestone 5)")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_companies";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    Harness h(27319, dir);
    auto& ann = h.addBot("Founder", {0.5f, 0.5f});
    auto& bob = h.addBot("Joiner", {2.5f, 0.5f});
    auto& cat = h.addBot("Rival", {4.5f, 0.5f});
    for (auto* b : {&ann, &bob, &cat})
    {
        REQUIRE(h.ready(*b));
        REQUIRE(h.act(*b, net::ActionKind::ChooseClass, {}, {"fighter"}).ok);
    }
    h.settle(0.5);
    const glm::vec3 me = h.server->combatantOf(ann.entityId())->position;
    const net::NetId gm = h.server->spawnCreature("guildmaster_npc", me + glm::vec3(2.0f, 0.0f, 2.0f));
    REQUIRE(gm);
    const i32 gmi = static_cast<i32>(gm);
    auto openCharter = [&](sim::BotClient& b)
    {
        REQUIRE(h.act(b, net::ActionKind::Talk, {gmi}).ok);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return b.dialogue().has_value() && b.dialogue()->text.find("Prove yourself") != std::string::npos; }));
        REQUIRE(h.act(b, net::ActionKind::DialogueChoose, {gmi, 1}).ok); // "I'd like to charter a company."
        REQUIRE(h.pumpUntil(3.0, [&]
        { return b.dialogue().has_value() && b.dialogue()->text.find("keeps the register") != std::string::npos; }));
        auto r = h.act(b, net::ActionKind::DialogueChoose, {gmi, 0}); // "Let me fill in the charter."
        REQUIRE_MESSAGE(r.ok, r.message);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return b.company().registrar == gm; }));
    };
    auto charter = [&](sim::BotClient& b, const char* name, const char* tag)
    { return h.act(b, net::ActionKind::CompanyCharter, {gmi}, {name, tag}); };

    // A charter needs the registrar's form, good names, and the fee.
    CHECK(charter(ann, "Iron Lanterns", "LAMP").message == "Ask a registrar to charter a company");
    openCharter(ann);
    CHECK(ann.company().id == 0);
    CHECK(ann.company().charterCost == 100);
    CHECK_FALSE(charter(ann, "Ir", "LAMP").ok);
    CHECK_FALSE(charter(ann, "Iron Lanterns", "L4").ok);
    CHECK(charter(ann, "Iron Lanterns", "lamp").message == "A charter costs 100 gold");
    h.server->debugGiveGold(ann.entityId(), 500);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann.gold() == 500; }));
    auto r = charter(ann, "Iron Lanterns", "lamp");
    REQUIRE_MESSAGE(r.ok, r.message);
    CHECK(r.message == "You founded Iron Lanterns <LAMP> for 100 gold");
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann.gold() == 400 && ann.company().id != 0; }));
    CHECK(ann.company().name == "Iron Lanterns");
    CHECK(ann.company().tag == "LAMP");
    CHECK(ann.company().rank == net::CompanyRank::Leader);
    CHECK(ann.company().registrar == 0);
    REQUIRE(ann.company().members.size() == 1);
    CHECK(ann.company().members[0].online);
    CHECK(h.server->companyNameOf(ann.entityId()) == "Iron Lanterns");
    CHECK(h.act(ann, net::ActionKind::Talk, {gmi}).ok); // the charter answer is refused now
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann.dialogue().has_value(); }));
    REQUIRE(h.act(ann, net::ActionKind::DialogueChoose, {gmi, 1}).ok);
    CHECK(h.act(ann, net::ActionKind::DialogueChoose, {gmi, 0}).message == "You already belong to Iron Lanterns");

    // Names and tags are taken without regard to case.
    openCharter(cat);
    h.server->debugGiveGold(cat.entityId(), 100);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return cat.gold() == 100; }));
    CHECK(charter(cat, "iron lanterns", "OWL").message == "There is already a company called Iron Lanterns");
    CHECK(charter(cat, "Night Owls", "Lamp").message == "Iron Lanterns already uses the tag LAMP");
    REQUIRE(charter(cat, "Night Owls", "OWL").ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return cat.company().tag == "OWL" && cat.gold() == 0; }));

    // Invites: from an officer or the leader, to someone online with no company.
    CHECK(h.act(bob, net::ActionKind::CompanyInvite, {}, {"Rival"}).message == "You're not in a company");
    CHECK_FALSE(h.act(ann, net::ActionKind::CompanyInvite, {}, {"Nobody"}).ok);
    CHECK(h.act(ann, net::ActionKind::CompanyInvite, {}, {"Rival"}).message == "Rival already belongs to Night Owls");
    CHECK(h.act(bob, net::ActionKind::CompanyRespond, {1}).message == "No company invite to answer");
    REQUIRE(h.act(ann, net::ActionKind::CompanyInvite, {}, {"Joiner"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return bob.companyInvite().has_value(); }));
    CHECK(bob.companyInvite()->from == "Founder");
    CHECK(bob.companyInvite()->tag == "LAMP");
    REQUIRE(h.act(bob, net::ActionKind::CompanyRespond, {0}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return count(ann, net::ChatChannel::System, "Joiner declined your invite.") == 1; }));
    REQUIRE(h.act(ann, net::ActionKind::CompanyInvite, {}, {"joiner"}).ok);
    h.settle(0.3);
    r = h.act(bob, net::ActionKind::CompanyRespond, {1});
    REQUIRE_MESSAGE(r.ok, r.message);
    CHECK(r.message == "You joined Iron Lanterns <LAMP>");
    REQUIRE(h.pumpUntil(3.0, [&]
    { return bob.company().members.size() == 2 && ann.company().members.size() == 2; }));
    CHECK(bob.company().rank == net::CompanyRank::Initiate);
    CHECK(bob.company().members[1].name == "Joiner");
    CHECK(count(ann, net::ChatChannel::System, "Joiner joined the company.") == 1);

    // An Initiate can't invite or remove anyone; the leader removes a lower rank.
    CHECK(h.act(bob, net::ActionKind::CompanyInvite, {}, {"Rival"}).message == "Your rank can't invite");
    CHECK(h.act(bob, net::ActionKind::CompanyKick, {}, {"Founder"}).message == "You can only remove a lower rank");
    CHECK(h.act(ann, net::ActionKind::CompanyKick, {}, {"Founder"}).message == "To go, leave the company");
    CHECK(h.act(bob, net::ActionKind::CompanyDisband).message == "Only the leader can disband the company");
    REQUIRE(h.act(ann, net::ActionKind::CompanyKick, {}, {"Joiner"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return bob.company().id == 0 && ann.company().members.size() == 1; }));
    CHECK(count(bob, net::ChatChannel::System, "You were removed from Iron Lanterns <LAMP>.") == 1);
    REQUIRE(h.act(ann, net::ActionKind::CompanyInvite, {}, {"Joiner"}).ok);
    h.settle(0.3);
    REQUIRE(h.act(bob, net::ActionKind::CompanyRespond, {1}).ok);

    // A restart keeps both companies, their members and the founder's gold.
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann.company().members.size() == 2; }));
    h.server->flushPersistence();
    h.restart();
    auto& ann2 = h.addBot("Founder", {0.5f, 0.5f});
    auto& bob2 = h.addBot("Joiner", {2.5f, 0.5f});
    auto& cat2 = h.addBot("Rival", {4.5f, 0.5f});
    for (auto* b : {&ann2, &bob2, &cat2}) REQUIRE(h.ready(*b));
    REQUIRE(h.pumpUntil(5.0, [&]
    { return ann2.company().members.size() == 2 && bob2.company().id != 0 && cat2.company().id != 0; }));
    CHECK(ann2.gold() == 400);
    CHECK(ann2.company().rank == net::CompanyRank::Leader);
    CHECK(bob2.company().rank == net::CompanyRank::Initiate);
    CHECK(cat2.company().name == "Night Owls");
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann2.company().members[1].online; }));

    // The leader leaves: the longest-serving member (no officers yet) leads; the last one out
    // ends the company; a leader can disband theirs.
    REQUIRE(h.act(ann2, net::ActionKind::CompanyLeave).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann2.company().id == 0 && bob2.company().rank == net::CompanyRank::Leader; }));
    CHECK(count(bob2, net::ChatChannel::System, "Joiner now leads the company.") == 1);
    REQUIRE(h.act(bob2, net::ActionKind::CompanyLeave).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return bob2.company().id == 0; }));
    CHECK(h.server->companyNameOf(bob2.entityId()).empty());
    REQUIRE(h.act(cat2, net::ActionKind::CompanyDisband).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return cat2.company().id == 0; }));
    CHECK(count(cat2, net::ChatChannel::System, "Night Owls <OWL> was disbanded by Rival.") == 1);

    // Walking away from the registrar closes the charter form.
    const net::NetId gm2 = h.server->spawnCreature("guildmaster_npc", h.server->combatantOf(ann2.entityId())->position + glm::vec3(2.0f, 0.0f, 2.0f));
    REQUIRE(gm2);
    REQUIRE(h.act(ann2, net::ActionKind::Talk, {static_cast<i32>(gm2)}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann2.dialogue().has_value(); }));
    REQUIRE(h.act(ann2, net::ActionKind::DialogueChoose, {static_cast<i32>(gm2), 1}).ok);
    REQUIRE(h.act(ann2, net::ActionKind::DialogueChoose, {static_cast<i32>(gm2), 0}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann2.company().registrar == gm2; }));
    h.server->debugTeleport(ann2.entityId(), h.server->combatantOf(ann2.entityId())->position + glm::vec3(20.0f, 0.0f, 0.0f));
    CHECK(h.pumpUntil(3.0, [&]
    { return ann2.company().registrar == 0; }));

    h.bots.clear();
    h.server->shutdown();
    h.server.reset();
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Company ranks: the permission table, promoting, demoting, notes, handing on leadership, succession and a restart (Stage 12 milestone 6)")
{
    // The table in game.json: the shipped defaults, a change, and a bad key.
    const auto cfg = parseGameConfig(R"({"companies": {"ranks": {"member": {"invite": true, "withdraw_gold": 50}}}})");
    REQUIRE(cfg);
    CHECK(cfg->companies.ranks[2].invite);
    CHECK(cfg->companies.ranks[2].withdrawGold == 50);
    CHECK(cfg->companies.ranks[1].kick);        // officers keep their defaults
    CHECK(cfg->companies.ranks[0].hall);        // the leader may do everything
    CHECK_FALSE(cfg->companies.ranks[3].invite);
    std::string err;
    CHECK_FALSE(parseGameConfig(R"({"companies": {"ranks": {"leader": {}}}})", &err));
    CHECK(err.find("leader may do everything") != std::string::npos);
    CHECK_FALSE(parseGameConfig(R"({"companies": {"ranks": {"member": {"withdraw_gold": -2}}}})"));

    const auto dir = std::filesystem::temp_directory_path() / "bq_test_company_ranks";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    Harness h(27320, dir);
    CHECK(h.content->config.companies.ranks[2].withdrawGold == 200); // the shipped table
    auto& ann = h.addBot("Founder", {0.5f, 0.5f});
    auto& bob = h.addBot("Joiner", {2.5f, 0.5f});
    auto& cat = h.addBot("Recruit", {4.5f, 0.5f});
    for (auto* b : {&ann, &bob, &cat}) REQUIRE(h.ready(*b));
    REQUIRE(h.act(ann, net::ActionKind::ChooseClass, {}, {"fighter"}).ok);
    h.settle(0.5);
    const net::NetId gm = h.server->spawnCreature("guildmaster_npc", h.server->combatantOf(ann.entityId())->position + glm::vec3(2.0f, 0.0f, 2.0f));
    REQUIRE(gm);
    const i32 gmi = static_cast<i32>(gm);
    REQUIRE(h.act(ann, net::ActionKind::Talk, {gmi}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann.dialogue().has_value(); }));
    REQUIRE(h.act(ann, net::ActionKind::DialogueChoose, {gmi, 1}).ok);
    REQUIRE(h.act(ann, net::ActionKind::DialogueChoose, {gmi, 0}).ok);
    h.server->debugGiveGold(ann.entityId(), 100);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann.gold() == 100 && ann.company().registrar == gm; }));
    REQUIRE(h.act(ann, net::ActionKind::CompanyCharter, {gmi}, {"Iron Lanterns", "LAMP"}).ok);
    for (auto [b, name] : {std::pair{&bob, "Joiner"}, std::pair{&cat, "Recruit"}})
    {
        REQUIRE(h.act(ann, net::ActionKind::CompanyInvite, {}, {name}).ok);
        h.settle(0.3);
        REQUIRE(h.act(*b, net::ActionKind::CompanyRespond, {1}).ok);
    }
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann.company().members.size() == 3; }));
    auto rankOf = [](const sim::BotClient& b, const char* name)
    {
        for (const auto& m : b.company().members)
            if (m.name == name) return m.rank;
        return net::CompanyRank::Initiate;
    };
    auto act = [&](sim::BotClient& b, net::ActionKind k, std::vector<std::string> strs)
    { return h.act(b, k, {}, std::move(strs)); };

    // Promoting: one rank at a time, never to your own rank; Officer is as far as it goes.
    CHECK(act(bob, net::ActionKind::CompanyPromote, {"Recruit"}).message == "Only for a lower rank than yours");
    auto r = act(ann, net::ActionKind::CompanyPromote, {"Joiner"});
    CHECK(r.message == "Joiner is a Member now");
    REQUIRE(act(ann, net::ActionKind::CompanyPromote, {"Joiner"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return bob.company().rank == net::CompanyRank::Officer; }));
    CHECK(count(cat, net::ChatChannel::System, "Founder promoted Joiner to Officer.") == 1);
    CHECK(act(ann, net::ActionKind::CompanyPromote, {"Joiner"}).message.find("/company lead") != std::string::npos);
    CHECK(act(ann, net::ActionKind::CompanyPromote, {"Founder"}).message == "Not yourself");
    // An Officer promotes and demotes below their own rank.
    REQUIRE(act(bob, net::ActionKind::CompanyPromote, {"Recruit"}).ok);
    CHECK(act(bob, net::ActionKind::CompanyPromote, {"Recruit"}).message == "Only to a rank below yours");
    REQUIRE(act(bob, net::ActionKind::CompanyDemote, {"Recruit"}).ok);
    CHECK(act(bob, net::ActionKind::CompanyDemote, {"Recruit"}).message == "Recruit is already an Initiate");
    CHECK(act(bob, net::ActionKind::CompanyDemote, {"Founder"}).message == "Only for a lower rank than yours");
    // The table: an Initiate can't invite or remove anyone; an Officer can.
    CHECK(act(cat, net::ActionKind::CompanyInvite, {"Nobody"}).message == "Your rank can't invite");
    CHECK(act(cat, net::ActionKind::CompanyKick, {"Joiner"}).message == "You can only remove a lower rank");

    // Notes: your own, or a lower rank's with the "notes" permission.
    CHECK(act(cat, net::ActionKind::CompanyNote, {"Recruit", "Fishing, mostly"}).message == "Note set");
    CHECK(act(cat, net::ActionKind::CompanyNote, {"Joiner", "Lazy"}).message == "You can only set your own note, or a lower rank's");
    CHECK(act(bob, net::ActionKind::CompanyNote, {"Recruit", "Promising angler"}).ok);
    CHECK_FALSE(act(bob, net::ActionKind::CompanyNote, {"Joiner", std::string(61, 'x')}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    {
        for (const auto& m : ann.company().members)
            if (m.name == "Recruit") return m.note == "Promising angler";
        return false;
    }));

    // Handing on leadership: the old leader becomes an Officer.
    CHECK(act(bob, net::ActionKind::CompanyLead, {"Recruit"}).message == "Only the leader can hand on leadership");
    r = act(ann, net::ActionKind::CompanyLead, {"Joiner"});
    REQUIRE_MESSAGE(r.ok, r.message);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return bob.company().rank == net::CompanyRank::Leader && ann.company().rank == net::CompanyRank::Officer; }));
    CHECK(count(cat, net::ChatChannel::System, "Founder handed leadership to Joiner.") == 1);

    // A restart keeps ranks and notes.
    h.server->flushPersistence();
    h.restart();
    auto& ann2 = h.addBot("Founder", {0.5f, 0.5f});
    auto& bob2 = h.addBot("Joiner", {2.5f, 0.5f});
    auto& cat2 = h.addBot("Recruit", {4.5f, 0.5f});
    for (auto* b : {&ann2, &bob2, &cat2}) REQUIRE(h.ready(*b));
    REQUIRE(h.pumpUntil(5.0, [&]
    { return cat2.company().members.size() == 3; }));
    CHECK(rankOf(cat2, "Joiner") == net::CompanyRank::Leader);
    CHECK(rankOf(cat2, "Founder") == net::CompanyRank::Officer);
    CHECK(rankOf(cat2, "Recruit") == net::CompanyRank::Initiate);
    CHECK(cat2.company().members[2].note == "Promising angler");

    // Succession: the leader leaves; the Officer (the founder) leads, not the Initiate.
    REQUIRE(h.act(bob2, net::ActionKind::CompanyLeave).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann2.company().rank == net::CompanyRank::Leader && cat2.company().members.size() == 2; }));
    CHECK(count(cat2, net::ChatChannel::System, "Founder now leads the company.") == 1);

    h.bots.clear();
    h.server->shutdown();
    h.server.reset();
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Company chat, tags and the message of the day: codecs (Stage 12 milestone 7)")
{
    net::ChatMessage m{net::ChatChannel::Company, "Founder", "", 7, "Lamps lit tonight", "LAMP"};
    auto d = net::decodeChatMessage(net::encode(m));
    REQUIRE(d);
    CHECK(d->channel == net::ChatChannel::Company);
    CHECK(d->tag == "LAMP");
    CHECK(net::decodeChatSend(net::encode(net::ChatSend{net::ChatChannel::Company, "", "hi"}))->channel == net::ChatChannel::Company);
    CHECK_FALSE(net::decodeChatSend(net::encode(net::ChatSend{net::ChatChannel::System, "", "hi"})));

    net::EntityAppearance a;
    a.id = 3;
    a.tag = "LAMP";
    auto da = net::decodeEntityAppearance(net::encode(a));
    REQUIRE(da);
    CHECK(da->tag == "LAMP");
    auto bad = net::encode(a);
    bad[bad.size() - 1 - 4 - 2] = 'X'; // the tag's last letter (the mount u32 and an empty title follow): still four letters, fine
    CHECK(net::decodeEntityAppearance(bad));
    bad.pop_back(); // cut short
    CHECK_FALSE(net::decodeEntityAppearance(bad));

    net::CompanyState s;
    s.id = 2;
    s.name = "Iron Lanterns";
    s.tag = "LAMP";
    s.motd = "Meet at the hall";
    s.members = {{"Founder", net::CompanyRank::Leader, true, 5, 0, ""}};
    auto ds = net::decodeCompanyState(net::encode(s));
    REQUIRE(ds);
    CHECK(ds->motd == "Meet at the hall");
    net::CompanyState none;
    none.motd = "no company, no message";
    CHECK_FALSE(net::decodeCompanyState(net::encode(none)));
}

TEST_CASE("Company chat, tags and the message of the day over the network: /c, tags in chat, on nameplates and in /who, the MOTD and login notices (Stage 12 milestone 7)")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_company_chat";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    Harness h(27321, dir);
    auto& ann = h.addBot("Founder", {0.5f, 0.5f});
    auto& bob = h.addBot("Joiner", {2.5f, 0.5f});
    auto& out = h.addBot("Outsider", {4.5f, 0.5f});
    for (auto* b : {&ann, &bob, &out}) REQUIRE(h.ready(*b));
    REQUIRE(h.act(ann, net::ActionKind::ChooseClass, {}, {"fighter"}).ok);
    h.settle(0.5);
    const net::NetId gm = h.server->spawnCreature("guildmaster_npc", h.server->combatantOf(ann.entityId())->position + glm::vec3(2.0f, 0.0f, 2.0f));
    REQUIRE(gm);
    const i32 gmi = static_cast<i32>(gm);
    REQUIRE(h.act(ann, net::ActionKind::Talk, {gmi}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann.dialogue().has_value(); }));
    REQUIRE(h.act(ann, net::ActionKind::DialogueChoose, {gmi, 1}).ok);
    REQUIRE(h.act(ann, net::ActionKind::DialogueChoose, {gmi, 0}).ok);
    h.server->debugGiveGold(ann.entityId(), 100);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann.gold() == 100 && ann.company().registrar == gm; }));
    REQUIRE(h.act(ann, net::ActionKind::CompanyCharter, {gmi}, {"Iron Lanterns", "LAMP"}).ok);
    REQUIRE(h.act(ann, net::ActionKind::CompanyInvite, {}, {"Joiner"}).ok);
    h.settle(0.3);
    REQUIRE(h.act(bob, net::ActionKind::CompanyRespond, {1}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann.company().members.size() == 2; }));

    auto heard = [](const sim::BotClient& b, net::ChatChannel ch, const std::string& text) -> const net::ChatMessage*
    {
        for (const auto& m : b.chat())
            if (m.channel == ch && m.text == text) return &m;
        return nullptr;
    };
    auto say = [&](sim::BotClient& b, net::ChatChannel ch, const std::string& text)
    { b.sendChat(ch, text); };

    // Company chat reaches members only, with the tag; outsiders are told they have no company.
    say(bob, net::ChatChannel::Company, "Lamps lit tonight");
    REQUIRE(h.pumpUntil(3.0, [&]
    { return heard(ann, net::ChatChannel::Company, "Lamps lit tonight") != nullptr; }));
    CHECK(heard(ann, net::ChatChannel::Company, "Lamps lit tonight")->tag == "LAMP");
    CHECK(heard(ann, net::ChatChannel::Company, "Lamps lit tonight")->from == "Joiner");
    say(out, net::ChatChannel::Company, "let me in");
    REQUIRE(h.pumpUntil(3.0, [&]
    { return count(out, net::ChatChannel::System, "You're not in a company.") == 1; }));
    CHECK_FALSE(heard(out, net::ChatChannel::Company, "Lamps lit tonight"));
    CHECK_FALSE(heard(ann, net::ChatChannel::Company, "let me in"));
    // Tags in other chat too: the outsider hears the founder's say with the tag, and its own without.
    say(ann, net::ChatChannel::Say, "Evening");
    say(out, net::ChatChannel::Say, "Hello");
    REQUIRE(h.pumpUntil(3.0, [&]
    { return heard(out, net::ChatChannel::Say, "Evening") && heard(ann, net::ChatChannel::Say, "Hello"); }));
    CHECK(heard(out, net::ChatChannel::Say, "Evening")->tag == "LAMP");
    CHECK(heard(ann, net::ChatChannel::Say, "Hello")->tag.empty());

    // Nameplates: the tag rides on the appearance, for everyone nearby.
    REQUIRE(h.pumpUntil(3.0, [&]
    {
        const auto* a = out.appearanceOf(ann.entityId());
        const auto* b = out.appearanceOf(bob.entityId());
        return a && b && a->tag == "LAMP" && b->tag == "LAMP";
    }));
    REQUIRE(out.appearanceOf(out.entityId()));
    CHECK(out.appearanceOf(out.entityId())->tag.empty());

    // /who: the tag in each row, and filtering by it.
    REQUIRE(h.act(out, net::ActionKind::WhoQuery, {0, 0}, {"", "", "lamp"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return out.whoLists() >= 1; }));
    REQUIRE(out.who().rows.size() == 2);
    CHECK(out.who().rows[0].tag == "LAMP");

    // The message of the day: the table's "motd" (an Initiate can't), heard by members, too long refused.
    CHECK(h.act(bob, net::ActionKind::CompanyMotd, {}, {"Joiner rules"}).message == "Your rank can't set the message of the day");
    // Longer than one action string: sent in 64-byte pieces and joined (as the client does).
    auto pieces = [](const std::string& t)
    {
        std::vector<std::string> out;
        for (size_t at = 0; at < t.size(); at += net::kMaxIdLength) out.push_back(t.substr(at, net::kMaxIdLength));
        return out;
    };
    CHECK_FALSE(h.act(ann, net::ActionKind::CompanyMotd, {}, pieces(std::string(201, 'x'))).ok);
    const std::string longMotd = "Raid on the barrow at dusk. " + std::string(150, 'z');
    REQUIRE(h.act(ann, net::ActionKind::CompanyMotd, {}, pieces(longMotd)).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return bob.company().motd == longMotd; }));
    REQUIRE(h.act(ann, net::ActionKind::CompanyMotd, {}, {"Meet at the hall"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return bob.company().motd == "Meet at the hall" && count(bob, net::ChatChannel::System, "<LAMP> Message of the day (Founder): Meet at the hall") == 1; }));

    // Leaving takes the tag off the nameplate.
    REQUIRE(h.act(bob, net::ActionKind::CompanyLeave).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    {
        const auto* b = out.appearanceOf(bob.entityId());
        return b && b->tag.empty();
    }));
    REQUIRE(h.act(ann, net::ActionKind::CompanyInvite, {}, {"Joiner"}).ok);
    h.settle(0.3);
    REQUIRE(h.act(bob, net::ActionKind::CompanyRespond, {1}).ok);
    h.settle(0.3);

    // A restart: the founder hears the MOTD at login, then that the joiner came online.
    h.server->flushPersistence();
    h.restart();
    auto& ann2 = h.addBot("Founder", {0.5f, 0.5f});
    REQUIRE(h.ready(ann2));
    REQUIRE(h.pumpUntil(3.0, [&]
    { return count(ann2, net::ChatChannel::System, "<LAMP> Message of the day: Meet at the hall") == 1; }));
    auto& bob2 = h.addBot("Joiner", {2.5f, 0.5f});
    REQUIRE(h.ready(bob2));
    REQUIRE(h.pumpUntil(3.0, [&]
    { return heard(ann2, net::ChatChannel::Company, "Joiner is online.") != nullptr; }));
    CHECK(heard(ann2, net::ChatChannel::Company, "Joiner is online.")->from.empty());

    h.bots.clear();
    h.server->shutdown();
    h.server.reset();
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Company halls: the purse, a Hall Clerk's ledger, leasing, rent, a lapsed lease, giving it up and a restart (Stage 12 milestone 9)")
{
    // The codec carries the purse, the hall and a ledger; a non-member has no purse or hall.
    net::CompanyState s;
    s.id = 3;
    s.name = "Iron Lanterns";
    s.tag = "LAMP";
    s.gold = 1234;
    s.hall = "Company hall, Ashford";
    s.rentDays = 5;
    s.rentDue = 100;
    s.clerk = 42;
    s.hallStatus = 1;
    s.hallName = s.hall;
    s.hallDown = 500;
    s.hallRent = 100;
    s.rentPeriod = 7;
    auto d = net::decodeCompanyState(net::encode(s));
    REQUIRE(d);
    CHECK(d->gold == 1234);
    CHECK(d->hall == "Company hall, Ashford");
    CHECK(d->rentDays == 5);
    CHECK(d->clerk == 42);
    CHECK(d->hallStatus == 1);
    CHECK(d->rentPeriod == 7);
    net::CompanyState none;
    none.gold = 5;
    CHECK_FALSE(net::decodeCompanyState(net::encode(none)));
    std::string err;
    CHECK_FALSE(parseGameConfig(R"({"companies": {"rent_days": 0}})", &err));
    CHECK(err.find("rent_days") != std::string::npos);

    const auto dir = std::filesystem::temp_directory_path() / "bq_test_company_halls";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    Harness h(27322, dir);
    CHECK(h.content->config.companies.hallDown == 500);
    auto& ann = h.addBot("Founder", {0.5f, 0.5f});
    auto& bob = h.addBot("Joiner", {2.5f, 0.5f});
    auto& cat = h.addBot("Stranger", {4.5f, 0.5f});
    for (auto* b : {&ann, &bob, &cat}) REQUIRE(h.ready(*b));
    REQUIRE(h.act(ann, net::ActionKind::ChooseClass, {}, {"fighter"}).ok);
    h.settle(0.5);
    const glm::vec3 at = h.server->combatantOf(ann.entityId())->position;
    const net::NetId gm = h.server->spawnCreature("guildmaster_npc", at + glm::vec3(2.0f, 0.0f, 2.0f));
    REQUIRE(gm);
    const i32 gmi = static_cast<i32>(gm);
    REQUIRE(h.act(ann, net::ActionKind::Talk, {gmi}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann.dialogue().has_value(); }));
    REQUIRE(h.act(ann, net::ActionKind::DialogueChoose, {gmi, 1}).ok);
    REQUIRE(h.act(ann, net::ActionKind::DialogueChoose, {gmi, 0}).ok);
    h.server->debugGiveGold(ann.entityId(), 1100);
    h.server->debugGiveGold(bob.entityId(), 100);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann.gold() == 1100 && ann.company().registrar == gm; }));
    REQUIRE(h.act(ann, net::ActionKind::CompanyCharter, {gmi}, {"Iron Lanterns", "LAMP"}).ok);
    REQUIRE(h.act(ann, net::ActionKind::CompanyInvite, {}, {"Joiner"}).ok);
    h.settle(0.3);
    REQUIRE(h.act(bob, net::ActionKind::CompanyRespond, {1}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann.company().members.size() == 2 && ann.gold() == 1000; }));

    // The clerk's ledger: what a hall costs, and whose it is.
    const net::NetId clerk = h.server->spawnCreature("hall_clerk", at + glm::vec3(2.0f, 0.0f, -2.0f)); // in reach of all three
    REQUIRE(clerk);
    const i32 ci = static_cast<i32>(clerk);
    auto ledger = [&](sim::BotClient& b, net::NetId c)
    {
        const auto talk = h.act(b, net::ActionKind::Talk, {static_cast<i32>(c)});
        REQUIRE_MESSAGE(talk.ok, talk.message);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return b.dialogue().has_value() && b.dialogue()->text.find("let by the week") != std::string::npos; }));
        auto r = h.act(b, net::ActionKind::DialogueChoose, {static_cast<i32>(c), 0}); // "Show me the ledger for this hall."
        REQUIRE_MESSAGE(r.ok, r.message);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return b.company().clerk == c; }));
    };
    CHECK(h.act(ann, net::ActionKind::CompanyLease, {ci}).message == "Ask a Hall Clerk to lease a hall");
    ledger(ann, clerk);
    CHECK(ann.company().hallStatus == 0);
    CHECK(ann.company().hallName.starts_with("Company hall"));
    CHECK(ann.company().hallDown == 500);
    CHECK(ann.company().hallRent == 100);
    CHECK(ann.company().rentPeriod == 7);
    CHECK(h.act(ann, net::ActionKind::CompanyLease, {ci}).message == "The lease takes 500 gold from the company purse, which holds 0");

    // The purse: every member pays in; it comes out of their own gold.
    CHECK(h.act(ann, net::ActionKind::CompanyDeposit, {0}).message == "How much gold?");
    CHECK(h.act(ann, net::ActionKind::CompanyDeposit, {5000}).message == "You don't have that much gold");
    CHECK(h.act(cat, net::ActionKind::CompanyDeposit, {5}).message == "You're not in a company");
    CHECK(h.act(ann, net::ActionKind::CompanyDeposit, {550}).message == "Put 550 gold in the company purse");
    REQUIRE(h.act(bob, net::ActionKind::CompanyDeposit, {100}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann.company().gold == 650 && bob.company().gold == 650 && ann.gold() == 450 && bob.gold() == 0; }));

    // Only a rank with "hall" leases; a stranger sees whose it is.
    ledger(bob, clerk);
    CHECK(h.act(bob, net::ActionKind::CompanyLease, {ci}).message == "Your rank can't lease a hall");
    auto r = h.act(ann, net::ActionKind::CompanyLease, {ci});
    REQUIRE_MESSAGE(r.ok, r.message);
    CHECK(r.message.starts_with("Leased Company hall"));
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann.company().gold == 150 && !bob.company().hall.empty() && ann.company().hallStatus == 1; }));
    CHECK(ann.company().rentDays >= 6);
    CHECK(ann.company().rentDays <= 7);
    CHECK(ann.company().rentDue == 100);
    CHECK(h.act(ann, net::ActionKind::CompanyLease, {ci}).message.starts_with("Your company already leases"));
    ledger(cat, clerk);
    CHECK(cat.company().hallStatus == 2);
    CHECK(cat.company().hallTenant == "Iron Lanterns");
    CHECK(h.act(cat, net::ActionKind::CompanyLease, {ci}).message == "Only a company can lease a hall");

    // A restart keeps the purse and the lease.
    h.server->flushPersistence();
    h.restart();
    auto& ann2 = h.addBot("Founder", {0.5f, 0.5f});
    auto& bob2 = h.addBot("Joiner", {2.5f, 0.5f});
    for (auto* b : {&ann2, &bob2}) REQUIRE(h.ready(*b));
    REQUIRE(h.pumpUntil(5.0, [&]
    { return ann2.company().gold == 150 && !ann2.company().hall.empty(); }));
    CHECK(ann2.gold() == 450);

    // Rent comes out of the purse each period; when the purse can't pay, the lease lapses.
    const i64 now = static_cast<i64>(std::time(nullptr));
    h.server->sweepHallRent(now + 8 * 86400);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann2.company().gold == 50 && !ann2.company().hall.empty(); }));
    h.server->sweepHallRent(now + 15 * 86400);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann2.company().hall.empty() && bob2.company().hall.empty(); }));
    CHECK(ann2.company().gold == 50);
    CHECK(h.act(ann2, net::ActionKind::CompanyRelease, {}).message == "Your company has no hall");

    // Lease again, then give it up.
    const net::NetId clerk2 = h.server->spawnCreature("hall_clerk", h.server->combatantOf(ann2.entityId())->position + glm::vec3(-2.0f, 0.0f, 2.0f));
    REQUIRE(clerk2);
    ledger(ann2, clerk2);
    CHECK(ann2.company().hallStatus == 0); // a free hall
    REQUIRE(h.act(ann2, net::ActionKind::CompanyDeposit, {450}).ok);
    REQUIRE(h.act(ann2, net::ActionKind::CompanyLease, {static_cast<i32>(clerk2)}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann2.company().gold == 0 && !ann2.company().hall.empty(); }));
    CHECK(h.act(bob2, net::ActionKind::CompanyRelease, {}).message == "Your rank can't give up the hall");
    CHECK(h.act(ann2, net::ActionKind::CompanyRelease, {}).message.starts_with("Gave up Company hall"));
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann2.company().hall.empty() && ann2.company().hallStatus == 0; }));
}

TEST_CASE("The company vault: opening it in the company's hall, putting in and taking out, rank limits a day, the purse, the log and a restart (Stage 12 milestone 10)")
{
    // The codec: slots, limits and log lines; a closed vault carries nothing.
    net::CompanyVault v;
    v.open = true;
    v.tabs = 2;
    v.slots = {{kVaultBase + 40, ItemStack{"oak_log", "", 12}}};
    v.gold = 900;
    v.goldLeft = 150;
    v.itemsLeft = -1;
    v.log = {{30, "Founder put 12 Oak Log in the vault."}};
    auto d = net::decodeCompanyVault(net::encode(v));
    REQUIRE(d);
    CHECK(d->open);
    REQUIRE(d->slots.size() == 1);
    CHECK(d->slots[0].ref == kVaultBase + 40);
    CHECK(d->goldLeft == 150);
    CHECK(d->itemsLeft == -1);
    REQUIRE(d->log.size() == 1);
    CHECK(d->log[0].text == "Founder put 12 Oak Log in the vault.");
    v.tabs = 1; // slot 40 is past one tab
    CHECK_FALSE(net::decodeCompanyVault(net::encode(v)));
    CHECK(net::decodeCompanyVault(net::encode(net::CompanyVault{})));
    CHECK_FALSE(parseGameConfig(R"({"companies": {"vault_tabs": 5}})"));

    const auto dir = std::filesystem::temp_directory_path() / "bq_test_company_vault";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    Harness h(27323, dir);
    auto& ann = h.addBot("Founder", {0.5f, 0.5f});
    auto& bob = h.addBot("Joiner", {2.5f, 0.5f});
    auto& cat = h.addBot("Stranger", {4.5f, 0.5f});
    for (auto* b : {&ann, &bob, &cat}) REQUIRE(h.ready(*b));
    REQUIRE(h.act(ann, net::ActionKind::ChooseClass, {}, {"fighter"}).ok);
    h.settle(0.5);
    const glm::vec3 at = h.server->combatantOf(ann.entityId())->position;
    const net::NetId gm = h.server->spawnCreature("guildmaster_npc", at + glm::vec3(2.0f, 0.0f, 2.0f));
    REQUIRE(gm);
    const i32 gmi = static_cast<i32>(gm);
    REQUIRE(h.act(ann, net::ActionKind::Talk, {gmi}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann.dialogue().has_value(); }));
    REQUIRE(h.act(ann, net::ActionKind::DialogueChoose, {gmi, 1}).ok);
    REQUIRE(h.act(ann, net::ActionKind::DialogueChoose, {gmi, 0}).ok);
    h.server->debugGiveGold(ann.entityId(), 2000);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann.gold() == 2000 && ann.company().registrar == gm; }));
    REQUIRE(h.act(ann, net::ActionKind::CompanyCharter, {gmi}, {"Iron Lanterns", "LAMP"}).ok);
    REQUIRE(h.act(ann, net::ActionKind::CompanyInvite, {}, {"Joiner"}).ok);
    h.settle(0.3);
    REQUIRE(h.act(bob, net::ActionKind::CompanyRespond, {1}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann.company().members.size() == 2; }));
    REQUIRE(h.act(ann, net::ActionKind::CompanyPromote, {}, {"Joiner"}).ok); // a Member: 200 gold and 5 things a day

    // The vault block, in reach of all three; no company has the hall yet.
    const auto vaultId = h.content->blockRegistry.find("company_vault");
    REQUIRE(vaultId);
    const glm::ivec3 cell{static_cast<i32>(std::floor(at.x)) + 2, static_cast<i32>(std::floor(at.y + 0.5f)), static_cast<i32>(std::floor(at.z)) + 1};
    REQUIRE(h.pumpUntil(3.0, [&]
    { return h.server->debugSetVoxel(sim::GameServer::kOverworld, cell, Voxel::make(*vaultId)); }));
    auto open = [&](sim::BotClient& b)
    { return h.act(b, net::ActionKind::CompanyVaultOpen, {cell.x, cell.y, cell.z}); };
    CHECK(open(ann).message == "Only a company that leases this hall can open its vault");

    const net::NetId clerk = h.server->spawnCreature("hall_clerk", at + glm::vec3(2.0f, 0.0f, -2.0f));
    REQUIRE(clerk);
    REQUIRE(h.act(ann, net::ActionKind::Talk, {static_cast<i32>(clerk)}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann.dialogue().has_value() && ann.dialogue()->text.find("let by the week") != std::string::npos; }));
    REQUIRE(h.act(ann, net::ActionKind::DialogueChoose, {static_cast<i32>(clerk), 0}).ok);
    REQUIRE(h.act(ann, net::ActionKind::CompanyDeposit, {1500}).ok);
    REQUIRE(h.act(ann, net::ActionKind::CompanyLease, {static_cast<i32>(clerk)}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return !ann.company().hall.empty() && ann.company().gold == 1000; }));

    // Opening: members only.
    CHECK(open(cat).message == "This vault belongs to Iron Lanterns");
    CHECK(h.act(ann, net::ActionKind::CompanyVaultMove, {0, kVaultBase, 0}).message == "Open your company's vault first");
    auto r = open(ann);
    REQUIRE_MESSAGE(r.ok, r.message);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann.vault().open; }));
    CHECK(ann.vault().tabs == 2);
    CHECK(ann.vault().gold == 1000);
    CHECK(ann.vault().goldLeft == -1); // the Leader: no limit
    REQUIRE_FALSE(ann.vault().log.empty());
    CHECK(ann.vault().log.front().text.starts_with("Founder leased Company hall"));

    // Putting in: the bag's oak logs into the vault, in one move.
    int logs = -1;
    for (int i = 0; i < kInventorySlots && logs < 0; ++i)
        if (const auto* st = std::get_if<ItemStack>(&ann.inventory().at(i)); st && st->item == "oak_log") logs = i;
    REQUIRE(logs >= 0);
    CHECK(h.act(ann, net::ActionKind::CompanyVaultMove, {logs, kVaultBase + 72, 0}).message == "Pick a bag or vault slot"); // past two tabs
    REQUIRE(h.act(ann, net::ActionKind::CompanyVaultMove, {logs, kVaultBase + 3, 0}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann.vault().slots.size() == 1 && std::holds_alternative<std::monostate>(ann.inventory().at(logs)); }));
    CHECK(ann.vault().log.front().text == "Founder put 20 Oak Log in the vault.");

    // Taking out: a Member may take five things a day, one at a time here.
    REQUIRE(open(bob).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return bob.vault().open && bob.vault().itemsLeft == 5 && bob.vault().goldLeft == 200; }));
    int empty = -1;
    for (int i = kInventorySlots - 1; i >= 0 && empty < 0; --i)
        if (std::holds_alternative<std::monostate>(bob.inventory().at(i))) empty = i;
    REQUIRE(empty >= 0);
    for (int i = 0; i < 5; ++i)
    {
        auto t = h.act(bob, net::ActionKind::CompanyVaultMove, {kVaultBase + 3, empty, 1});
        REQUIRE_MESSAGE(t.ok, t.message);
    }
    CHECK(h.act(bob, net::ActionKind::CompanyVaultMove, {kVaultBase + 3, empty, 1}).message == "Your rank may take 5 things a day from the vault");
    REQUIRE(h.pumpUntil(3.0, [&]
    {
        const auto* st = std::get_if<ItemStack>(&bob.inventory().at(empty));
        return st && st->count == 5 && bob.vault().itemsLeft == 0;
    }));
    CHECK(ann.vault().log.front().text == "Joiner took 1 Oak Log from the vault."); // ann's open window sees it too
    // Putting back is never limited, and moving within the vault isn't taking.
    REQUIRE(h.act(bob, net::ActionKind::CompanyVaultMove, {empty, kVaultBase + 3, 2}).ok);
    REQUIRE(h.act(bob, net::ActionKind::CompanyVaultMove, {kVaultBase + 3, kVaultBase + 40, 0}).ok);

    // The purse: a Member's 200 gold a day.
    CHECK(h.act(bob, net::ActionKind::CompanyWithdraw, {250}).message == "Your rank may take 200 gold a day from the purse (200 left today)");
    REQUIRE(h.act(bob, net::ActionKind::CompanyWithdraw, {150}).ok);
    CHECK(h.act(bob, net::ActionKind::CompanyWithdraw, {60}).message == "Your rank may take 200 gold a day from the purse (50 left today)");
    CHECK(h.act(ann, net::ActionKind::CompanyWithdraw, {5000}).message == "The purse holds 850 gold");
    REQUIRE(h.pumpUntil(3.0, [&]
    { return bob.gold() == 150 && bob.vault().gold == 850 && bob.vault().goldLeft == 50; }));

    // A restart keeps the vault, the log and what each took today.
    h.server->flushPersistence();
    h.restart();
    auto& ann2 = h.addBot("Founder", {0.5f, 0.5f});
    auto& bob2 = h.addBot("Joiner", {2.5f, 0.5f});
    for (auto* b : {&ann2, &bob2}) REQUIRE(h.ready(*b));
    h.settle(0.5);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return h.server->debugSetVoxel(sim::GameServer::kOverworld, cell, Voxel::make(*vaultId)); }));
    REQUIRE(h.act(bob2, net::ActionKind::CompanyVaultOpen, {cell.x, cell.y, cell.z}).ok);
    REQUIRE(h.pumpUntil(5.0, [&]
    { return bob2.vault().open; }));
    CHECK(bob2.vault().itemsLeft == 0);
    CHECK(bob2.vault().goldLeft == 50);
    CHECK(bob2.vault().gold == 850);
    REQUIRE(bob2.vault().slots.size() == 1);
    CHECK(bob2.vault().slots[0].ref == kVaultBase + 40);
    CHECK(std::get<ItemStack>(bob2.vault().slots[0].content).count == 17);
    CHECK(bob2.vault().log.front().text == "Joiner took 150 gold from the purse.");
    const auto out = h.server->auditRows({"joiner", "vault_out"}); // Stage 16 milestone 9: kept over the restart
    REQUIRE_FALSE(out.empty());
    CHECK(h.server->auditText(out.front()).find("Joiner took 150 gold from the vault of ") != std::string::npos);
    CHECK_FALSE(h.server->auditRows({"founder", "vault_in"}).empty());
    CHECK(bob2.gold() == 150);

    // Giving up the hall closes the vault.
    REQUIRE(h.act(ann2, net::ActionKind::CompanyRelease, {}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return !bob2.vault().open; }));
    CHECK(h.act(bob2, net::ActionKind::CompanyVaultOpen, {cell.x, cell.y, cell.z}).message == "Only a company that leases this hall can open its vault");
}

TEST_CASE("World guilds: the guild data, its checks, what each guild offers and the guildmaster's lines (Stage 12 milestone 11)")
{
    // Parsing: a guild needs reputation, a where line and distinct halls.
    auto parse = [](const std::string& guild, bool reputation = true)
    {
        FactionDatabase db;
        std::string err;
        const std::string json = std::string(R"({ "factions": [ { "id": "g", "name": "G", "reputation": )") + (reputation ? "true" : "false") +
            R"(, "guild": )" + guild + " } ] }";
        const bool ok = db.parse(json, &err);
        return std::make_pair(ok, err);
    };
    CHECK(parse(R"({ "halls": ["temple_small"], "where": "In towns." })").first);
    CHECK(parse(R"({ "where": "Nowhere fixed." })").first);
    CHECK(parse(R"({ "halls": ["a"], "where": "x" })", false).second.find("needs reputation") != std::string::npos);
    CHECK(parse(R"({ "halls": ["a"] })").second.find("guild.where") != std::string::npos);
    CHECK(parse(R"({ "halls": ["a", "a"], "where": "x" })").second.find("twice") != std::string::npos);
    CHECK(parse(R"({ "halls": [""], "where": "x" })").second.find("empty") != std::string::npos);
    {
        FactionDatabase db;
        std::string err;
        REQUIRE(db.parse(R"({ "factions": [ { "id": "a" }, { "id": "b", "guild": { "where": "x" } } ] })", &err));
        REQUIRE(db.guilds().size() == 1);
        CHECK(db.guilds()[0]->id == "b");
        CHECK_FALSE(db.find("a")->guild);
    }

    // The shipped four (the Thieves Guild waits for the rogue class).
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::string err;
    auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);
    std::vector<std::string> ids;
    for (const FactionDef* g : content->factions.guilds())
    {
        ids.push_back(g->id);
        CHECK_FALSE(g->guild->halls.empty());
        for (const auto& h : g->guild->halls) CHECK_MESSAGE(content->stamps.find(h), h);
    }
    std::sort(ids.begin(), ids.end());
    CHECK(ids == std::vector<std::string>{"artificers_guild", "bounty_hunters_guild", "mages_guild", "temple"});

    auto has = [](const std::vector<std::string>& v, const std::string& s)
    { return std::find(v.begin(), v.end(), s) != v.end(); };
    const auto& tiers = content->factions.tiers();
    {
        const GuildSummary t = summarizeGuild(*content, *content->factions.find("temple"));
        CHECK(has(t.staff, "Temple Priest"));
        CHECK(has(t.staff, "Shrine Keeper"));
        // Hostile: its people won't serve you; from Friendly up, the Shrine Keeper's discounts.
        REQUIRE_FALSE(t.unlocks.empty());
        CHECK(tiers[static_cast<size_t>(t.unlocks.front().tier)].id == "hostile");
        CHECK(t.unlocks.front().penalty);
        int discounts = 0;
        for (const auto& u : t.unlocks)
            if (u.text.find("% off at the Shrine Keeper") != std::string::npos)
            {
                ++discounts;
                CHECK(tiers[static_cast<size_t>(u.tier)].discount > 0.0);
            }
        CHECK(discounts == 3);
        for (size_t i = 1; i < t.unlocks.size(); ++i) CHECK(t.unlocks[i - 1].tier <= t.unlocks[i].tier);
    }
    {
        const GuildSummary m = summarizeGuild(*content, *content->factions.find("mages_guild"));
        CHECK(has(m.staff, "Master Enchanter"));
        // Friendly opens the Master Enchanter's two locked recipe scrolls.
        int recipes = 0;
        for (const auto& u : m.unlocks)
            if (u.text.find("from the Master Enchanter") != std::string::npos)
            {
                ++recipes;
                CHECK(tiers[static_cast<size_t>(u.tier)].id == "friendly");
            }
        CHECK(recipes == 2);
        bool crypt = false;
        for (const QuestDef* q : m.quests) crypt = crypt || q->giver.is(QuestSourceKind::Org, "mages_guild");
        CHECK(crypt);
        CHECK(m.bounties == 0);
    }
    {
        const GuildSummary b = summarizeGuild(*content, *content->factions.find("bounty_hunters_guild"));
        int bounties = 0;
        for (const auto& q : content->quests.quests()) bounties += q.bounty && q.turnIn && q.turnIn->is(QuestSourceKind::Org, "bounty_hunters_guild");
        CHECK(bounties > 0);
        CHECK(b.bounties == bounties);
        CHECK(has(b.staff, "Bounty Hunter"));
    }

    // The guildmaster talks about them: a node per guild, each leading back.
    const DialogueDef* gm = content->dialogue.find("guildmaster_talk");
    REQUIRE(gm);
    const DialogueNode* guilds = gm->node("guilds");
    REQUIRE(guilds);
    int named = 0;
    for (const auto& c : guilds->choices)
        if (!c.next.empty())
        {
            const DialogueNode* n = gm->node(c.next);
            REQUIRE(n);
            ++named;
            bool back = false;
            for (const auto& cc : n->choices) back = back || cc.next == "guilds";
            CHECK(back);
        }
    CHECK(named == 4);
    for (const char* start : {"greet", "seasoned"})
    {
        bool reaches = false;
        for (const auto& c : gm->node(start)->choices) reaches = reaches || c.next == "guilds";
        CHECK_MESSAGE(reaches, start);
    }
}

TEST_CASE("Community Lua: OnMailReceived, OnCompanyChanged, OnFriendOnline, bq.mail.send and bq.company (Stage 12 milestone 12)")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_community_lua";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    Harness h(27324, dir);
    auto* ann = &h.addBot("Scribe", {0.5f, 0.5f});
    auto* bob = &h.addBot("Courier", {2.5f, 0.5f});
    REQUIRE(h.ready(*ann));
    REQUIRE(h.ready(*bob));
    // The Dev panel's +1000 gold (milestone 14, for the play test).
    REQUIRE(h.act(*ann, net::ActionKind::DevGold, {1000}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann->gold() == 1000; }));
    CHECK_FALSE(h.act(*ann, net::ActionKind::DevGold, {0}).ok);
    REQUIRE(h.server->scripts());
    script::ScriptHost& lua = *h.server->scripts();
    sol::table out = lua.lua().create_table();
    lua.lua()["out"] = out;
    lua.lua()["ann"] = static_cast<double>(ann->entityId());
    auto run = [&](const std::string& src)
    {
        const auto err = lua.runString(src, "test");
        CHECK_MESSAGE(!err, src << ": " << err.value_or(""));
        return !err;
    };
    auto refused = [&](const std::string& src)
    { return lua.runString(src, "test").has_value(); }; // a Lua error
    REQUIRE(run(R"(
        out.mail, out.company, out.friends = {}, {}, {}
        bq.events.on('OnMailReceived', function(e) out.mail[#out.mail + 1] = e end)
        bq.events.on('OnCompanyChanged', function(e) out.company[#out.company + 1] = e.change .. ':' .. e.member .. ':' .. e.by .. ':' .. e.tag end)
        bq.events.on('OnFriendOnline', function(e) out.friends[#out.friends + 1] = e end)
    )"));

    // bq.mail.send: a system letter by name, with gold and an item, arrives at once.
    REQUIRE(run(R"(out.ok, out.why = bq.mail.send('courier', 'Your reward', 'Well done.', {from = 'The Temple', gold = 25, items = { {item = 'oak_log', count = 3} }}))"));
    CHECK(out.get<bool>("ok"));
    REQUIRE(h.pumpUntil(3.0, [&]
    { return bob->mail().letters.size() == 1; }));
    const auto& l = bob->mail().letters.front();
    CHECK(l.from == "The Temple");
    CHECK(l.subject == "Your reward");
    CHECK(l.gold == 25);
    CHECK(l.items.size() == 1);
    CHECK(count(*bob, net::ChatChannel::System, "New mail from The Temple: Your reward") == 1);
    h.settle(0.2);
    REQUIRE(out.get<sol::table>("mail").size() == 1);
    sol::table got = out.get<sol::table>("mail")[1];
    CHECK(got.get<double>("player") == static_cast<double>(bob->entityId()));
    CHECK(got.get<std::string>("to") == "Courier");
    CHECK(got.get<std::string>("from") == "The Temple");
    CHECK(got.get<double>("gold") == 25.0);
    CHECK(got.get<double>("items") == 1.0);
    CHECK_FALSE(got.get<bool>("returned"));
    // By entity id; a stranger and bad arguments.
    REQUIRE(run("out.ok = bq.mail.send(ann, 'Hello', '')"));
    CHECK(out.get<bool>("ok"));
    REQUIRE(run("out.ok, out.why = bq.mail.send('Nobody At All', 'Hello', '')"));
    CHECK_FALSE(out.get<bool>("ok"));
    CHECK(out.get<std::string>("why") == "no such player");
    CHECK(refused("bq.mail.send(ann, 'x', '', {items = { {item = 'no_such_item'} }})"));
    CHECK(refused("bq.mail.send(ann, 'x', '', {gold = 100001})"));
    CHECK(refused("bq.mail.send(ann, '', '')"));
    h.settle(0.2);
    CHECK(out.get<sol::table>("mail").size() == 2);

    // Companies: chartering, joining, a promotion, the hall-less release refused; bq.company.
    const net::NetId gm = h.server->spawnCreature("guildmaster_npc", h.server->combatantOf(ann->entityId())->position + glm::vec3(2.0f, 0.0f, 2.0f));
    REQUIRE(gm);
    const i32 gmi = static_cast<i32>(gm);
    REQUIRE(h.act(*ann, net::ActionKind::Talk, {gmi}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann->dialogue().has_value(); }));
    REQUIRE(h.act(*ann, net::ActionKind::DialogueChoose, {gmi, 1}).ok);
    REQUIRE(h.act(*ann, net::ActionKind::DialogueChoose, {gmi, 0}).ok);
    h.server->debugGiveGold(ann->entityId(), 100);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann->gold() >= 100 && ann->company().registrar == gm; }));
    REQUIRE(h.act(*ann, net::ActionKind::CompanyCharter, {gmi}, {"Quill Keepers", "INK"}).ok);
    REQUIRE(h.act(*ann, net::ActionKind::CompanyInvite, {}, {"Courier"}).ok);
    h.settle(0.3);
    REQUIRE(h.act(*bob, net::ActionKind::CompanyRespond, {1}).ok);
    REQUIRE(h.act(*ann, net::ActionKind::CompanyPromote, {}, {"Courier"}).ok);
    h.settle(0.3);
    std::vector<std::string> changes;
    for (const auto& [_, v] : out.get<sol::table>("company")) changes.push_back(v.as<std::string>());
    CHECK(changes == std::vector<std::string>{"chartered:Scribe::INK", "joined:Courier::INK", "promoted:Courier:Scribe:INK"});
    REQUIRE(run(R"(
        local c = bq.company.of('courier')
        out.cname, out.ctag, out.crank, out.cleader, out.cmembers = c.name, c.tag, c.rank, c.leader, #c.members
        out.mrank, out.mplayer = c.members[2].rank, c.members[2].player
        out.found = bq.company.find('INK') ~= nil and bq.company.find('quill keepers') ~= nil
        out.none = bq.company.find('Nobody') == nil and bq.company.of(999999) == nil
        out.logged = bq.company.log(c.id, 'The Temple sent a gift.')
        out.unlogged = bq.company.log(424242, 'x')
    )"));
    CHECK(out.get<std::string>("cname") == "Quill Keepers");
    CHECK(out.get<std::string>("ctag") == "INK");
    CHECK(out.get<std::string>("crank") == "Member");
    CHECK(out.get<std::string>("cleader") == "Scribe");
    CHECK(out.get<double>("cmembers") == 2.0);
    CHECK(out.get<std::string>("mrank") == "Member");
    CHECK(out.get<double>("mplayer") == static_cast<double>(bob->entityId()));
    CHECK(out.get<bool>("found"));
    CHECK(out.get<bool>("none"));
    CHECK(out.get<bool>("logged"));
    CHECK_FALSE(out.get<bool>("unlogged"));
    CHECK(refused("bq.company.log(1, '')"));
    const persist::CompanyRecord* rec = nullptr;
    for (const auto& [_, c] : h.server->companies())
        if (c.tag == "INK") rec = &c;
    REQUIRE(rec);
    REQUIRE_FALSE(rec->log.empty());
    CHECK(rec->log.back().text == "The Temple sent a gift.");

    // Friends: Scribe watches Courier; Courier logs out and back in.
    REQUIRE(h.act(*ann, net::ActionKind::FriendAdd, {}, {"Courier"}).ok);
    h.drop(*bob);
    h.settle(1.0);
    bob = &h.addBot("Courier", {2.5f, 0.5f});
    REQUIRE(h.ready(*bob));
    REQUIRE(h.pumpUntil(5.0, [&]
    { return out.get<sol::table>("friends").size() == 1; }));
    sol::table fr = out.get<sol::table>("friends")[1];
    CHECK(fr.get<double>("player") == static_cast<double>(ann->entityId()));
    CHECK(fr.get<double>("friend") == static_cast<double>(bob->entityId()));
    CHECK(fr.get<std::string>("name") == "Courier");

    // Leaving and disbanding: the purse goes to the last leader by mail (milestone 14).
    REQUIRE(h.act(*ann, net::ActionKind::CompanyDeposit, {50}).ok);
    const size_t lettersBefore = ann->mail().letters.size();
    REQUIRE(h.act(*bob, net::ActionKind::CompanyLeave).ok);
    REQUIRE(h.act(*ann, net::ActionKind::CompanyDisband).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return ann->mail().letters.size() == lettersBefore + 1; }));
    CHECK(ann->mail().letters.front().from == "Quill Keepers");
    CHECK(ann->mail().letters.front().gold == 50);
    CHECK(count(*ann, net::ChatChannel::System, "The purse and vault of Quill Keepers wait at the mailbox: 1 letter.") == 1);
    h.settle(0.3);
    changes.clear();
    for (const auto& [_, v] : out.get<sol::table>("company")) changes.push_back(v.as<std::string>());
    REQUIRE(changes.size() == 5);
    CHECK(changes[3] == "left:Courier::INK");
    CHECK(changes[4] == "disbanded::Scribe:INK");
}

TEST_CASE("Community at scale: a full company, full friend lists, a login burst, busy mail and the invite allowance (Stage 12 milestone 13)")
{
    // 32 players in-process (scripts\run_load_test.ps1 -Community runs 128 over the network).
    constexpr int kN = 32;
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_community_scale";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    Harness h(27325, dir, true);
    std::vector<sim::BotClient*> b;
    std::vector<std::string> names;
    for (int i = 0; i < kN; ++i)
    {
        names.push_back(std::format("Load{:02}", i + 1));
        b.push_back(&h.addBot(names.back().c_str(), {0.5f + static_cast<float>(i % 8) * 2.0f, 0.5f + static_cast<float>(i / 8) * 2.0f}));
    }
    for (auto* x : b) REQUIRE(h.ready(*x));
    (void)h.server->takeSeconds();

    // Everyone landed in one company; the login burst reached each roster a few times, not once per login.
    auto rosterFull = [&]
    {
        return std::all_of(b.begin(), b.end(), [&](const sim::BotClient* x)
        {
            return x->company().members.size() == kN && std::all_of(x->company().members.begin(), x->company().members.end(), [](const auto& m)
            { return m.online; });
        });
    };
    REQUIRE(h.pumpUntil(6.0, rosterFull));
    CHECK(b[0]->company().tag == "LOAD");
    CHECK(b[0]->company().rank == net::CompanyRank::Leader);
    CHECK(b[1]->company().rank == net::CompanyRank::Member);
    int most = 0;
    for (auto* x : b) most = std::max(most, x->companyStates());
    MESSAGE("rosters received in the login burst: at most " << most << " per player");
    CHECK(most < kN / 2);

    // Full friend lists: each befriends everyone else.
    for (int i = 0; i < kN; ++i)
        for (int j = 0; j < kN; ++j)
            if (i != j) b[static_cast<size_t>(i)]->sendAction(net::ActionKind::FriendAdd, {}, {names[static_cast<size_t>(j)]});
    REQUIRE(h.pumpUntil(10.0, [&]
    { return std::all_of(b.begin(), b.end(), [](const sim::BotClient* x)
      { return x->friends().friends.size() == kN - 1; }); }));

    // Half log out and back in: those who stayed hear every one, but their lists go out a few times.
    const int listsBefore = b[0]->friendsStates(), rostersBefore = b[0]->companyStates();
    for (int i = kN / 2; i < kN; ++i) h.drop(*b[static_cast<size_t>(i)]);
    h.settle(1.0);
    for (int i = kN / 2; i < kN; ++i) b[static_cast<size_t>(i)] = &h.addBot(names[static_cast<size_t>(i)].c_str(), {0.5f, 0.5f + static_cast<float>(i)});
    for (int i = kN / 2; i < kN; ++i) REQUIRE(h.ready(*b[static_cast<size_t>(i)]));
    REQUIRE(h.pumpUntil(6.0, [&]
    { return rosterFull() && std::all_of(b[0]->friends().friends.begin(), b[0]->friends().friends.end(), [](const auto& f)
      { return f.online; }); }));
    CHECK(count(*b[0], net::ChatChannel::System, "is online.") == kN / 2);
    CHECK(count(*b[0], net::ChatChannel::System, "has gone offline.") == kN / 2);
    MESSAGE("for 16 logouts and 16 logins, Load01 got " << b[0]->friendsStates() - listsBefore << " friend lists and "
                                                        << b[0]->companyStates() - rostersBefore << " rosters");
    CHECK(b[0]->friendsStates() - listsBefore <= 8);
    CHECK(b[0]->companyStates() - rostersBefore <= 8);

    // The allowance: ten letters at once go, the rest wait; invites share it.
    sim::BotClient& spammer = *b[1];
    std::vector<u32> ids;
    for (int i = 0; i < 12; ++i)
    {
        net::MailSend m;
        m.to = names[2];
        m.subject = std::format("Flood {}", i);
        ids.push_back(spammer.sendMail(std::move(m)));
    }
    REQUIRE(h.pumpUntil(5.0, [&]
    { return std::all_of(ids.begin(), ids.end(), [&](u32 id)
      { return spammer.result(id).has_value(); }); }));
    int sent = 0, slowed = 0;
    for (u32 id : ids)
    {
        sent += spammer.result(id)->ok ? 1 : 0;
        slowed += spammer.result(id)->message == sim::GameServer::kSlowDown ? 1 : 0;
    }
    CHECK(sent == 10);
    CHECK(slowed == 2);
    CHECK(h.act(spammer, net::ActionKind::PartyInvite, {}, {names[3]}).message == sim::GameServer::kSlowDown);
    h.settle(3.2);
    CHECK(h.act(spammer, net::ActionKind::PartyInvite, {}, {names[3]}).ok);
    CHECK(h.act(spammer, net::ActionKind::FriendRemove, {}, {names[3]}).ok); // lists aren't rationed

    // Busy mail: everyone else writes to Load01 at once (the flooder has spent their allowance).
    for (int i = 2; i < kN; ++i)
    {
        net::MailSend m;
        m.to = names[0];
        m.subject = "Hello from " + names[static_cast<size_t>(i)];
        b[static_cast<size_t>(i)]->sendMail(std::move(m));
    }
    REQUIRE(h.pumpUntil(5.0, [&]
    { return b[0]->mail().letters.size() == kN - 2; }));
    CHECK(b[2]->mail().letters.size() == 10);

    u64 social = 0;
    double playerSeconds = 0.0, worst = 0.0, tickMax = 0.0;
    for (const auto& s : h.server->takeSeconds())
        if (s.players)
        {
            social += s.socialBytes;
            playerSeconds += static_cast<double>(s.players) * s.duration;
            worst = std::max(worst, static_cast<double>(s.socialBytes) / 1024.0 / s.players);
            tickMax = std::max(tickMax, s.tickMaxMs);
        }
    REQUIRE(playerSeconds > 0.0);
    MESSAGE("social traffic: " << static_cast<double>(social) / 1024.0 / playerSeconds << " KB/s per player, worst second " << worst
                               << " KB/s, slowest tick " << tickMax << " ms");
    CHECK(static_cast<double>(social) / 1024.0 / playerSeconds < 2.0);
}
