// Stage 16 milestone 8: roles, moderators' commands, mutes and bans (docs/MODERATION.md), over
// real ENet with key-file logins; test_lobby.cpp covers bans in the character lobby.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/net/ItemMessages.h"
#include "bq/net/SocialMessages.h"
#include "bq/persist/AuditStore.h"
#include "bq/persist/CharacterStore.h"
#include "bq/persist/ModerationStore.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"

#include <glm/geometric.hpp>

#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <thread>

using namespace bq;

namespace
{

constexpr u16 kPort = 27384;

struct Rig
{
    vfs::AssetSystem assets;
    std::optional<GameContent> content;
    JobSystem jobs;
    std::filesystem::path dir = std::filesystem::temp_directory_path() / "bq_test_moderation";
    std::unique_ptr<sim::GameServer> server;
    std::vector<std::unique_ptr<sim::BotClient>> bots;
    Clock::time_point start = Clock::now();
    double nextTick = 0.0;
    u64 tick = 0;

    Rig()
    {
        REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
        std::string err;
        content = loadGameContent(assets.vfs, &err);
        REQUIRE_MESSAGE(content, err);
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        startServer();
    }
    ~Rig()
    {
        stopServer();
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    void startServer(bool banLoopback = false)
    {
        sim::GameServerConfig cfg;
        cfg.host.port = kPort;
        cfg.host.bindLoopbackOnly = true;
        cfg.host.contentHash = content->contentHash;
        cfg.host.tickRate = 20;
        cfg.allowDebugSpawn = true;
        cfg.dataDir = dir;
        cfg.vfs = &assets.vfs;
        cfg.starterKit = sim::demoStarterKit();
        cfg.banLoopback = banLoopback;
        server = std::make_unique<sim::GameServer>(*content, 1337, jobs, cfg);
        REQUIRE(server->start());
    }
    void stopServer()
    {
        bots.clear();
        if (server) server->shutdown();
        server.reset();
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
                nextTick = now + 0.05;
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
    sim::BotClient& add(const std::string& name, glm::vec2 spawn = {6.5f, 6.5f})
    {
        sim::BotConfig b;
        b.port = kPort;
        b.name = name;
        b.contentHash = content->contentHash;
        b.streamRadius = 2;
        b.stationary = true;
        b.spawn = spawn;
        bots.push_back(std::make_unique<sim::BotClient>(b));
        REQUIRE(bots.back()->start());
        return *bots.back();
    }
    sim::BotClient& join(const std::string& name, glm::vec2 spawn = {6.5f, 6.5f})
    {
        auto& b = add(name, spawn);
        REQUIRE(pumpUntil(10.0, [&]
        { return b.connected() && b.character() && b.haveInventory(); }));
        return b;
    }
    void leave(sim::BotClient& b)
    {
        const size_t before = server->playerCount();
        b.stop();
        std::erase_if(bots, [&](const auto& p)
        { return p.get() == &b; });
        pumpUntil(3.0, [&]
        { return server->playerCount() < before; });
    }
    // Tries to join and is turned away.
    net::ServerReject refused(const std::string& name)
    {
        auto& b = add(name);
        REQUIRE(pumpUntil(10.0, [&]
        { return b.rejection().has_value() || b.connected(); }));
        REQUIRE_MESSAGE(b.rejection(), name);
        const net::ServerReject r = *b.rejection();
        std::erase_if(bots, [&](const auto& p)
        { return p.get() == &b; });
        return r;
    }
    net::ActionResult mod(sim::BotClient& b, const std::string& line)
    {
        const u32 id = b.sendModCommand(line);
        REQUIRE(pumpUntil(5.0, [&]
        { return b.result(id).has_value(); }));
        const auto r = *b.result(id);
        settle(0.2);
        return r;
    }
};

size_t count(const sim::BotClient& b, const std::string& text)
{
    size_t n = 0;
    for (const auto& m : b.chat()) n += m.text.find(text) != std::string::npos ? 1 : 0;
    return n;
}

} // namespace

TEST_CASE("Moderation: only the right roles can use the commands, and never upwards")
{
    Rig rig;
    CHECK(!rig.server->runServerCommand("role Ada admin").ok); // nobody has that name yet
    auto& ada = rig.join("Ada");
    auto& moe = rig.join("Moe");
    auto& pat = rig.join("Pat");

    for (const char* line : {"kick Pat", "mute Pat 5", "unmute Pat", "ban Pat 1", "unban Pat", "announce hi", "tp Pat", "summon Pat", "inspect Pat", "audit Pat", "gm on", "role Moe admin", "reload", "restore Pat"})
        CHECK_MESSAGE(!rig.mod(moe, line).ok, line);
    CHECK(moe.banners() == 0);
    CHECK((moe.character()->flags & (net::kCharMod | net::kCharAdmin)) == 0);

    REQUIRE(rig.server->runServerCommand("role Ada admin").ok);
    REQUIRE(rig.mod(ada, "role moe mod").ok); // names in any case
    CHECK((ada.character()->flags & net::kCharAdmin) != 0);
    CHECK((moe.character()->flags & (net::kCharMod | net::kCharAdmin)) == net::kCharMod);

    CHECK(!rig.mod(moe, "role Pat mod").ok); // admins only
    CHECK(!rig.mod(moe, "reload").ok);
    CHECK(rig.mod(moe, "restore Pat").message == "Only admins can do that");
    CHECK(!rig.mod(moe, "kick Ada").ok); // not upwards, sideways or oneself
    CHECK(!rig.mod(moe, "ban Ada 1").ok);
    CHECK(!rig.mod(moe, "mute moe 5").ok);
    CHECK(!rig.mod(ada, "role Ada player").ok);
    CHECK(!rig.mod(moe, "ban Pat perm").ok); // a mod's bans last 3 days at most
    CHECK(!rig.mod(moe, "ban Pat 4").ok);
    CHECK(!rig.mod(moe, "ban Pat").ok);
    CHECK(!rig.mod(moe, "ban Pat -1").ok);
    CHECK(!rig.mod(moe, "ban Nobody 1").ok);
    CHECK(!rig.mod(moe, "dance Pat").ok);
    CHECK(pat.connected());

    REQUIRE(rig.mod(moe, "announce The gates open at noon").ok);
    CHECK(pat.banners() == 1);
    CHECK(count(pat, "[Announcement] The gates open at noon") == 1);

    // The tag is the moderator's choice, seen on the nameplate and in chat, and goes with the role.
    REQUIRE(rig.mod(moe, "gm on").ok);
    REQUIRE(rig.pumpUntil(3.0, [&]
    { return pat.appearanceOf(moe.entityId()) && pat.appearanceOf(moe.entityId())->gm; }));
    moe.sendChat(net::ChatChannel::World, "need help?");
    REQUIRE(rig.pumpUntil(3.0, [&]
    { return count(pat, "need help?") == 1; }));
    CHECK(pat.chat().back().gm);
    REQUIRE(rig.mod(ada, "role Moe player").ok);
    CHECK(rig.pumpUntil(3.0, [&]
    { return !pat.appearanceOf(moe.entityId())->gm; }));
    CHECK(!rig.mod(moe, "announce again").ok);

    CHECK(rig.mod(ada, "reload").ok);

    REQUIRE(rig.mod(ada, "kick Pat calm down").ok);
    REQUIRE(rig.pumpUntil(5.0, [&]
    { return pat.rejection().has_value() && rig.server->playerCount() == 2; }));
    CHECK(pat.rejection()->reason == net::DisconnectReason::Kicked);
    CHECK(pat.rejection()->message.find("calm down") != std::string::npos);
    auto& back = rig.join("Pat"); // a kick isn't a ban
    CHECK(back.connected());
}

TEST_CASE("Moderation: a mute stops chat, mail and trade requests, and outlasts a restart")
{
    Rig rig;
    rig.join("Ada");
    auto* pat = &rig.join("Pat");
    REQUIRE(rig.server->runServerCommand("mute Pat 60 shouting").ok);
    auto silenced = [&]
    {
        sim::BotClient& ada = *rig.bots.front();
        rig.settle(0.5); // the notice of the mute itself
        const size_t before = count(*pat, "You're muted until");
        pat->sendChat(net::ChatChannel::World, "psst world");
        pat->sendChat(net::ChatChannel::Whisper, "psst ada", "Ada");
        rig.settle(0.6);
        CHECK(count(ada, "psst") == 0);
        CHECK(count(*pat, "You're muted until") == before + 2);
        CHECK(count(*pat, "Reason: shouting") >= 1);
        const u32 trade = pat->sendAction(net::ActionKind::TradeRequest, {}, {"Ada"});
        net::MailSend letter;
        letter.to = "Ada";
        letter.subject = "psst";
        const u32 mail = pat->sendMail(letter);
        REQUIRE(rig.pumpUntil(5.0, [&]
        { return pat->result(trade) && pat->result(mail); }));
        CHECK(pat->result(trade)->message.find("muted") != std::string::npos);
        CHECK(pat->result(mail)->message.find("muted") != std::string::npos);
    };
    silenced();
    rig.stopServer();
    rig.startServer();
    rig.join("Ada");
    pat = &rig.join("Pat");
    silenced();
    REQUIRE(rig.server->runServerCommand("unmute Pat").ok);
    CHECK(!rig.server->runServerCommand("unmute Pat").ok);
    pat->sendChat(net::ChatChannel::World, "psst, I'm back");
    CHECK(rig.pumpUntil(3.0, [&]
    { return count(*rig.bots.front(), "I'm back") == 1; }));
}

TEST_CASE("Moderation: a ban turns them away with why and until when, by account and address")
{
    Rig rig;
    auto& pat = rig.join("Old Pat");
    rig.join("Moe");
    REQUIRE(rig.server->runServerCommand("role Moe mod").ok);
    REQUIRE(rig.server->runServerCommand("ban Old Pat 7 cheating at dice").ok); // a name with a space
    REQUIRE(rig.pumpUntil(5.0, [&]
    { return pat.rejection().has_value() && rig.server->playerCount() == 1; }));
    CHECK(pat.rejection()->reason == net::DisconnectReason::Banned);
    // A mod can neither lift an admin's long ban nor shorten it.
    CHECK(!rig.mod(*rig.bots.back(), "unban Old Pat").ok);
    CHECK(!rig.mod(*rig.bots.back(), "ban Old Pat 1").ok);

    // After a restart: still banned. 127.0.0.1 isn't banned with it, unless asked to be.
    rig.stopServer();
    rig.startServer();
    const auto r = rig.refused("Old Pat");
    CHECK(r.reason == net::DisconnectReason::Banned);
    CHECK(r.message.find("until 20") != std::string::npos);
    CHECK(r.message.find("cheating at dice") != std::string::npos);
    rig.join("Stranger");

    rig.stopServer();
    rig.startServer(true);
    CHECK(rig.refused("Someone Else").reason == net::DisconnectReason::Banned);
    CHECK(rig.refused("Stranger").reason == net::DisconnectReason::Banned);
    rig.join("Moe"); // moderators aren't caught by an address
    CHECK(!rig.server->runServerCommand("role \"Someone Else\" mod").ok); // the refused name wasn't taken

    REQUIRE(rig.server->runServerCommand("unban Old Pat").ok); // lifts both
    rig.join("Stranger");
    rig.join("Old Pat");

    // Given while they're offline: the address is the last one they used.
    rig.leave(*rig.bots.back());
    REQUIRE(rig.server->runServerCommand("ban \"Old Pat\" perm").ok);
    CHECK(rig.refused("Old Pat").message.find("for good") != std::string::npos);
    CHECK(rig.refused("Third").reason == net::DisconnectReason::Banned);
}

TEST_CASE("Moderation: go to a player, bring one, and inspect them on or offline")
{
    Rig rig;
    auto& moe = rig.join("Moe", {6.5f, 6.5f});
    auto& pat = rig.join("Pat", {60.5f, 6.5f});
    REQUIRE(rig.server->runServerCommand("role Moe mod").ok);
    rig.settle(1.0);
    const glm::vec3 home = moe.position(), far = pat.position();
    REQUIRE(glm::distance(home, far) > 40.0f);
    REQUIRE(rig.mod(moe, "tp Pat").ok);
    CHECK(rig.pumpUntil(5.0, [&]
    { return glm::distance(moe.position(), far) < 5.0f; }));
    rig.server->debugTeleport(moe.entityId(), home);
    rig.settle(0.5);
    REQUIRE(rig.mod(moe, "summon Pat").ok);
    CHECK(rig.pumpUntil(5.0, [&]
    { return glm::distance(pat.position(), home) < 5.0f; }));
    CHECK(!rig.server->runServerCommand("tp Pat").ok); // the server has nowhere to stand

    REQUIRE(rig.mod(moe, "inspect Pat").ok);
    CHECK(count(moe, "Pat: player, online, account key file, address 127.0.0.1") == 1);
    CHECK(count(moe, "Level 1 adventurer") == 1);
    CHECK(count(moe, "Oak Log x16") == 1);
    CHECK(count(moe, "Bank: nothing") == 1);
    rig.leave(pat);
    REQUIRE(rig.mod(moe, "inspect Pat").ok);
    CHECK(count(moe, "Pat: player, offline") == 1);
    CHECK(count(moe, "Oak Log x16") == 2);
    CHECK(!rig.mod(moe, "tp Pat").ok);
}

TEST_CASE("Moderation: protocol v34 round trips, kept tags, and ended punishments are dropped")
{
    const auto c = net::decodeModCommand(net::encode(net::ModCommand{7, "ban Pat 3 spam"}));
    REQUIRE(c);
    CHECK(c->requestId == 7);
    CHECK(c->line == "ban Pat 3 spam");
    CHECK(net::decodeModCommand(net::encode(net::ModCommand{1, std::string(1000, 'x')}))->line.size() == net::kMaxModCommandLength);
    CHECK(net::decodeServerMessage(net::encode(net::ServerMessage{"hi", true}))->banner);
    CHECK(net::decodeChatMessage(net::encode(net::ChatMessage{net::ChatChannel::Say, "Moe", "", 3, "hi", "LAMP", true}))->gm);
    auto cut = net::encode(net::ModCommand{7, "x"});
    cut.pop_back();
    CHECK(!net::decodeModCommand(cut));
    CHECK(!net::companyTagProblem("gm").empty());
    CHECK(net::companyTagProblem("GMX").empty());

    persist::Database db;
    REQUIRE(db.open(":memory:"));
    REQUIRE(persist::store::migrate(db));
    namespace st = persist::store;
    REQUIRE(st::savePunishment(db, {"ban", "p_a", "A", "1.2.3.4", 100, 200, "r", "Moe"}));
    REQUIRE(st::savePunishment(db, {"mute", "p_a", "A", "", 100, 0, "", "Moe"}));
    REQUIRE(st::savePunishment(db, {"mute", "p_a", "A", "", 100, 900, "", "Ada"})); // replaces it
    auto all = st::loadPunishments(db, 150);
    CHECK(all.size() == 2);
    all = st::loadPunishments(db, 200);
    REQUIRE(all.size() == 1);
    CHECK(all[0].by == "Ada");
    REQUIRE(st::saveRole(db, {"p_a", "mod", "Ada", 5}));
    CHECK(st::loadRoles(db).size() == 1);
    REQUIRE(st::saveRole(db, {"p_a", "player", "Ada", 6}));
    CHECK(st::loadRoles(db).empty());
}

TEST_CASE("Audit: rows are kept, found by name, kind and age, and pruned (milestone 9, schema v23)")
{
    persist::Database db;
    REQUIRE(db.open(":memory:"));
    REQUIRE(persist::store::migrate(db));
    CHECK(db.userVersion() == persist::kGameSchemaVersion);
    std::vector<persist::AuditRow> rows{{100, "trade", "ada", "pat", "{}"}, {200, "mail_sent", "pat", "moe", "{}"}, {300, "mail_taken", "moe", "pat", "{}"},
        {400, "login", "ada", "", "{}"}};
    REQUIRE(persist::store::appendAudit(db, rows));
    using persist::store::searchAudit;
    CHECK(searchAudit(db, {}).size() == 4);
    CHECK(searchAudit(db, {}).front().kind == "login"); // the newest first
    CHECK(searchAudit(db, {"pat"}).size() == 3);       // by either side
    CHECK(searchAudit(db, {"pat", "mail"}).size() == 2);
    CHECK(searchAudit(db, {"pat", "mail_sent"}).size() == 1);
    CHECK(searchAudit(db, {"pat", {}, 200}).size() == 2);
    CHECK(searchAudit(db, {"pat", {}, 0, 1}).size() == 1);
    CHECK(searchAudit(db, {"pa"}).empty()); // whole names only
    CHECK(searchAudit(db, {"' OR 1=1 --"}).empty());
    CHECK(persist::store::pruneAudit(db, 300) == 2);
    CHECK(persist::store::pruneAudit(db, 300) == 0);
    CHECK(searchAudit(db, {}).size() == 2);
}

TEST_CASE("Audit: moderators read trades, visits and commands, over a restart (milestone 9)")
{
    Rig rig;
    auto* moe = &rig.join("Moe", {6.5f, 6.5f});
    auto& pat = rig.join("Pat", {7.5f, 6.5f});
    REQUIRE(rig.server->runServerCommand("role Moe mod").ok);
    rig.settle(0.5);

    // A trade: Moe's oak logs for nothing.
    const auto act = [&](sim::BotClient& b, net::ActionKind k, std::vector<i32> ints, std::vector<std::string> strs = {})
    {
        const u32 id = b.sendAction(k, std::move(ints), std::move(strs));
        REQUIRE(rig.pumpUntil(5.0, [&]
        { return b.result(id).has_value(); }));
        REQUIRE_MESSAGE(b.result(id)->ok, b.result(id)->message);
    };
    int logs = -1;
    for (int i = 0; i < kEquipBase && logs < 0; ++i)
        if (const auto* s = std::get_if<ItemStack>(&moe->inventory().at(i)); s && s->item == "oak_log") logs = i;
    REQUIRE(logs >= 0);
    act(*moe, net::ActionKind::TradeRequest, {}, {"Pat"});
    act(pat, net::ActionKind::TradeRespond, {1});
    act(*moe, net::ActionKind::TradeOffer, {0, logs, 5});
    act(*moe, net::ActionKind::TradeAccept, {});
    act(pat, net::ActionKind::TradeAccept, {});

    REQUIRE(rig.mod(*moe, "audit Pat trade").ok);
    CHECK(rig.pumpUntil(5.0, [&]
    { return count(*moe, "Pat gave Moe nothing for Oak Log x5") == 1; }));
    CHECK(count(*moe, "Audit of Pat, trade, 90 days, newest last:") == 1);
    CHECK(count(pat, "Audit of") == 0);

    rig.leave(pat);
    REQUIRE(rig.mod(*moe, "audit pat log 7").ok); // several kinds at once
    CHECK(rig.pumpUntil(5.0, [&]
    { return count(*moe, "Pat left after") == 1; }));
    CHECK(count(*moe, "Pat came in from 127.0.0.1") == 1);
    REQUIRE(rig.mod(*moe, "inspect Pat").ok); // its newest rows follow
    CHECK(rig.pumpUntil(5.0, [&]
    { return count(*moe, "Pat came in from 127.0.0.1") == 2; }));

    CHECK(!rig.mod(*moe, "audit").ok);
    CHECK(!rig.mod(*moe, "audit Pat dancing").ok);
    REQUIRE(rig.mod(*moe, "audit Gone Fishing mail 3").ok); // nobody's name now: still searched
    CHECK(rig.pumpUntil(5.0, [&]
    { return count(*moe, "Audit of Gone Fishing, mail, 3 days: nothing") == 1; }));

    // Every command that worked, by whom and to whom, is there; refused ones aren't.
    REQUIRE(rig.mod(*moe, "mute Pat 5 shouting").ok);
    CHECK(!rig.mod(*moe, "ban Pat perm").ok);
    rig.stopServer();
    rig.startServer();
    const auto mods = rig.server->auditRows({"pat", "mod"});
    REQUIRE_FALSE(mods.empty());
    CHECK(mods.front().actor == "moe");
    CHECK(rig.server->auditText(mods.front()).find("Moe: /mute Pat 5 shouting") != std::string::npos);
    CHECK(rig.server->auditRows({"moe", "logout"}).size() == 1); // stopping the server ends the visit
    CHECK(rig.server->auditRows({"moe", "login"}).size() == 1);
    CHECK(rig.server->auditRows({"moe", "created"}).size() == 1);
}

TEST_CASE("Console: players, save, help and commands without a slash, for the server alone (milestone 10)")
{
    Rig rig;
    auto& moe = rig.join("Moe");
    REQUIRE(rig.server->runServerCommand("role Moe admin").ok);
    for (const char* line : {"players", "save", "help", "shutdown 5", "shutdown now", "shutdown cancel"}) CHECK_MESSAGE(!rig.mod(moe, line).ok, line); // not even admins
    CHECK_FALSE(rig.server->shutdownDue());

    const auto on = rig.server->runServerCommand("players");
    CHECK(on.message == "1 player on");
    REQUIRE(on.lines.size() == 1);
    CHECK(on.lines[0] == "Moe: level 1, admin, account key file, address 127.0.0.1, 0 min");
    CHECK(rig.server->runServerCommand("save").ok);
    CHECK_FALSE(rig.server->runServerCommand("help").lines.empty());
    CHECK(rig.server->runServerCommand("  /announce Hello").ok); // a slash does no harm
    CHECK(rig.server->runServerCommand("kick").message == "Use: kick name [reason]");
    CHECK_FALSE(rig.server->runServerCommand("").ok);
    CHECK_FALSE(rig.server->runServerCommand("/").ok);
}

TEST_CASE("Console: a shutdown counts down to the players, can be called off, and then is due (milestone 10)")
{
    Rig rig;
    auto& pat = rig.join("Pat");
    const auto run = [&](const char* line)
    { return rig.server->runServerCommand(line); };
    for (const char* bad : {"shutdown soon", "shutdown 0", "shutdown -5", "shutdown 5x", "shutdown 99999", "shutdown cancel"}) CHECK_MESSAGE(!run(bad).ok, bad);
    CHECK(count(pat, "shuts down") == 0);

    CHECK(run("shutdown 6").message == "Shutting down in 6 minutes");
    rig.settle(0.3);
    CHECK(count(pat, "The server shuts down in 6 minutes.") == 1);
    CHECK(pat.banners() == 1);
    auto& late = rig.join("Late"); // told on arriving
    CHECK(rig.pumpUntil(3.0, [&]
    { return count(late, "The server shuts down in 6 minutes.") == 1; }));

    // A new time replaces the old one. Then on to the last 10 seconds, without the wait.
    CHECK(run("shutdown 1").ok);
    rig.settle(0.3);
    CHECK(count(pat, "The server shuts down in 1 minute.") == 1);
    rig.start -= std::chrono::seconds(50);
    CHECK(rig.pumpUntil(3.0, [&]
    { return count(pat, "The server shuts down in 10 seconds.") == 1; }));
    rig.settle(0.3);
    CHECK(count(pat, "shuts down") == 3); // each mark once
    CHECK_FALSE(rig.server->shutdownDue());
    CHECK(run("shutdown cancel").ok);
    rig.start -= std::chrono::seconds(15);
    rig.settle(0.3);
    CHECK(count(pat, "The shutdown is called off.") == 1);
    CHECK_FALSE(rig.server->shutdownDue());

    CHECK(run("shutdown").message == "Shutting down in 10 seconds");
    rig.start -= std::chrono::seconds(11);
    rig.settle(0.2);
    CHECK(rig.server->shutdownDue());
    CHECK(run("shutdown cancel").ok);
    CHECK(run("shutdown now").ok);
    CHECK(rig.server->shutdownDue());
}

TEST_CASE("Limits: a flood of actions is held to 30 a second, answered, and does no lasting harm (milestone 11)")
{
    Rig rig;
    auto& flood = rig.join("Flood");
    auto& calm = rig.join("Calm");
    rig.settle(0.5);
    std::vector<u32> ids;
    for (int i = 0; i < 100; ++i) ids.push_back(flood.sendAction(net::ActionKind::TradeCancel)); // fails: not trading
    REQUIRE(rig.pumpUntil(5.0, [&]
    { return flood.result(ids.back()).has_value(); }));
    size_t slowed = 0;
    for (const u32 id : ids)
    {
        REQUIRE(flood.result(id));
        slowed += flood.result(id)->message == sim::GameServer::kSlowDown ? 1 : 0;
    }
    CHECK(slowed >= 25); // 60 at once, and 30 a second after
    CHECK(slowed <= 40);
    CHECK(flood.connected());
    // Nobody else is slowed, and the flood is over in a moment.
    const u32 other = calm.sendAction(net::ActionKind::TradeCancel);
    REQUIRE(rig.pumpUntil(5.0, [&]
    { return calm.result(other).has_value(); }));
    CHECK(calm.result(other)->message != sim::GameServer::kSlowDown);
    rig.settle(0.5);
    const u32 later = flood.sendAction(net::ActionKind::TradeCancel);
    REQUIRE(rig.pumpUntil(5.0, [&]
    { return flood.result(later).has_value(); }));
    CHECK(flood.result(later)->message != sim::GameServer::kSlowDown);
}

TEST_CASE("Limits: a key file can't take a kept name either, and a server blocks its own words (milestone 11)")
{
    Rig rig;
    rig.join("Fenwick");
    CHECK(rig.refused("Admin").reason == net::DisconnectReason::NameTaken);
    CHECK(rig.refused("Banker").reason == net::DisconnectReason::NameTaken);
    rig.stopServer();
    {
        std::ofstream f(rig.dir / "blocked_names.txt");
        f << "# ours\nfenwick\n";
    }
    rig.startServer();
    CHECK(rig.refused("Old Fenwick").reason == net::DisconnectReason::NameTaken);
    rig.join("Fenwick"); // whoever has a name keeps it
}
