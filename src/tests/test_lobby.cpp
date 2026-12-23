// Stage 16 milestone 3: the character lobby (docs/PERSISTENCE.md#the-character-lobby).
// A GameServer with Master Server logins (a fake Master Server behind a real MasterClient) and
// clients driving the lobby themselves over ENet: list, create, delete, select.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/net/ClientConnection.h"
#include "bq/net/ItemMessages.h"
#include "bq/net/MasterClient.h"
#include "bq/persist/CharacterStore.h"
#include "bq/persist/Database.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <functional>
#include <memory>
#include <thread>

using namespace bq;

namespace
{

constexpr u16 kPort = 27380;

net::HttpResponse fakeMaster(const net::HttpRequest& req)
{
    net::HttpResponse res;
    res.transportOk = true;
    res.statusCode = 200;
    res.body = "{}";
    if (req.url.ends_with("/servers/register")) res.body = R"({"serverId":"srv_test"})";
    if (!req.url.ends_with("/auth/validate")) return res;
    const auto token = nlohmann::json::parse(req.body).value("token", "");
    if (token == "tok_alice") res.body = R"({"valid":true,"playerId":"p_alice","displayName":"Alice","expiresAt":4102444800})";
    else if (token == "tok_bob") res.body = R"({"valid":true,"playerId":"p_bob","displayName":"Bob","expiresAt":4102444800})";
    else res.body = R"({"valid":false,"reason":"invalid"})";
    return res;
}

// A client in the lobby, keeping what the server said.
struct LobbyClient
{
    net::ClientConnection conn;
    std::optional<net::CharacterList> list;
    std::vector<net::CharacterActionResult> results;

    void take()
    {
        for (auto& m : conn.takeMessages())
        {
            if (const auto l = net::decodeCharacterList(m)) list = l;
            else if (const auto r = net::decodeCharacterActionResult(m)) results.push_back(*r);
        }
    }
    bool has(const std::string& name) const
    {
        if (!list) return false;
        for (const auto& c : list->characters)
            if (c.name == name) return true;
        return false;
    }
    const net::CharacterEntry* entry(const std::string& name) const
    {
        if (list)
            for (const auto& c : list->characters)
                if (c.name == name) return &c;
        return nullptr;
    }
};

struct Rig
{
    vfs::AssetSystem assets;
    std::optional<GameContent> content;
    JobSystem jobs;
    std::filesystem::path dir = std::filesystem::temp_directory_path() / "bq_test_lobby";
    std::unique_ptr<net::MasterClient> master;
    std::unique_ptr<sim::GameServer> server;
    std::vector<std::unique_ptr<LobbyClient>> clients;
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
    }
    ~Rig()
    {
        stopServer();
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    void startServer(int startLevel = 1, u32 maxCharacters = 4, sim::AuthMode auth = sim::AuthMode::Master)
    {
        net::MasterServerConfig mc;
        mc.url = "http://master.test";
        mc.serverSecret = "secret";
        mc.port = kPort;
        mc.heartbeatSeconds = 300.0;
        master = std::make_unique<net::MasterClient>(mc, fakeMaster);
        master->start();
        sim::GameServerConfig cfg;
        cfg.host.port = kPort;
        cfg.host.bindLoopbackOnly = true;
        cfg.host.contentHash = content->contentHash;
        cfg.host.tickRate = 20;
        cfg.allowDebugSpawn = true;
        cfg.dataDir = dir;
        cfg.auth = auth;
        cfg.master = master.get();
        cfg.maxCharacters = maxCharacters;
        cfg.startLevel = startLevel;
        server = std::make_unique<sim::GameServer>(*content, 1337, jobs, cfg);
        REQUIRE(server->start());
    }
    void stopServer()
    {
        clients.clear();
        if (server) server->shutdown();
        server.reset();
        if (master) master->shutdown();
        master.reset();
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
            for (auto& c : clients)
            {
                c->conn.service(0);
                c->take();
            }
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    }
    // Signs in and waits for the character list.
    LobbyClient& signIn(const std::string& token)
    {
        clients.push_back(std::make_unique<LobbyClient>());
        LobbyClient& c = *clients.back();
        net::ClientHello hello;
        hello.contentHash = content->contentHash;
        hello.playerName = "ignored";
        hello.streamRadius = 2;
        hello.hasDebugSpawn = true;
        hello.debugSpawnX = 6.5f;
        hello.debugSpawnZ = 6.5f;
        hello.sessionToken = token;
        REQUIRE(c.conn.connect("127.0.0.1", kPort, hello));
        REQUIRE(pumpUntil(5.0, [&]
        { return c.list.has_value(); }));
        CHECK(c.conn.state() == net::ConnectionState::Lobby);
        return c;
    }
    net::CharacterActionResult ask(LobbyClient& c, const net::Packet& request)
    {
        const size_t before = c.results.size();
        const auto kept = c.list;
        c.list.reset();
        REQUIRE(c.conn.send(net::Channel::Control, request));
        REQUIRE(pumpUntil(5.0, [&]
        { return c.results.size() > before; }));
        const auto r = c.results.back();
        if (r.ok) REQUIRE(pumpUntil(5.0, [&]
        { return c.list.has_value(); })); // a success sends the new list
        else c.list = kept;
        return r;
    }
    void enter(LobbyClient& c, const std::string& name)
    {
        const auto* e = c.entry(name);
        REQUIRE(e);
        REQUIRE(c.conn.send(net::Channel::Control, net::encode(net::CharacterSelect{e->key})));
        REQUIRE(pumpUntil(8.0, [&]
        { return c.conn.state() == net::ConnectionState::Connected; }));
    }
    void leave(LobbyClient& c)
    {
        c.conn.disconnect(net::DisconnectReason::ClientQuit, 0);
        std::erase_if(clients, [&](const auto& p)
        { return p.get() == &c; });
        pumpUntil(0.5, []
        { return false; });
    }
};

} // namespace

TEST_CASE("Lobby: create characters, refuse bad or taken names, and enter the world with one")
{
    Rig rig;
    rig.startServer(1, 2);
    auto& alice = rig.signIn("tok_alice");
    REQUIRE(alice.list);
    CHECK(alice.list->maxSlots == 2);
    CHECK(alice.list->characters.empty());
    CHECK(rig.server->playerCount() == 0); // nobody is in the world from the lobby

    for (const char* bad : {"x", "9lives", "Two  Spaces", "Trailing ", "Bad!Name", "ThisNameIsFarTooLongToUse"})
    {
        const auto r = rig.ask(alice, net::encode(net::CharacterCreate{bad}));
        CHECK_MESSAGE(!r.ok, bad);
        CHECK(r.reason == net::DisconnectReason::BadMessage);
    }
    // Milestone 11: 3-16 characters, nobody's staff or NPC, and no blocked word.
    CHECK(rig.ask(alice, net::encode(net::CharacterCreate{"Mi"})).reason == net::DisconnectReason::BadMessage);
    CHECK(rig.ask(alice, net::encode(net::CharacterCreate{"Mira the Seventeen"})).reason == net::DisconnectReason::BadMessage);
    for (const char* kept : {"GM Mira", "Admin", "Banker", "Mira Sh1t"})
    {
        const auto r = rig.ask(alice, net::encode(net::CharacterCreate{kept}));
        CHECK_MESSAGE(!r.ok, kept);
        CHECK_MESSAGE(r.reason == net::DisconnectReason::NameTaken, kept);
    }
    auto r = rig.ask(alice, net::encode(net::CharacterCreate{"Mira"}));
    REQUIRE(r.ok);
    CHECK(alice.has("Mira"));
    r = rig.ask(alice, net::encode(net::CharacterCreate{"mira"}));
    CHECK_FALSE(r.ok);
    CHECK(r.reason == net::DisconnectReason::NameTaken);
    REQUIRE(rig.ask(alice, net::encode(net::CharacterCreate{"Mira Second"})).ok);
    REQUIRE(alice.list->characters.size() == 2);
    CHECK(alice.list->characters[0].name == "Mira"); // in the order made
    r = rig.ask(alice, net::encode(net::CharacterCreate{"Third"}));
    CHECK_FALSE(r.ok);
    CHECK(r.reason == net::DisconnectReason::CharacterLimit);

    // Bob sees none of Alice's, and can't take or delete hers.
    auto& bob = rig.signIn("tok_bob");
    CHECK(bob.list->characters.empty());
    CHECK(rig.ask(bob, net::encode(net::CharacterCreate{"Mira"})).reason == net::DisconnectReason::NameTaken);
    CHECK(rig.ask(bob, net::encode(net::CharacterDelete{"mira"})).reason == net::DisconnectReason::NameTaken);
    CHECK(rig.ask(bob, net::encode(net::CharacterSelect{"mira"})).reason == net::DisconnectReason::NameTaken);

    rig.enter(alice, "Mira");
    REQUIRE(rig.pumpUntil(3.0, [&]
    { return rig.server->playerCount() == 1; }));
    REQUIRE(alice.conn.welcome());

    // Mira is in the world: Alice's second sign-in can't delete or select her.
    auto& again = rig.signIn("tok_alice");
    CHECK(rig.ask(again, net::encode(net::CharacterDelete{"mira"})).reason == net::DisconnectReason::AlreadyOnline);
    CHECK(rig.ask(again, net::encode(net::CharacterSelect{"mira"})).reason == net::DisconnectReason::AlreadyOnline);
}

TEST_CASE("Lobby: a new character is deleted for good and its name is free at once")
{
    Rig rig;
    rig.startServer();
    auto& alice = rig.signIn("tok_alice");
    REQUIRE(rig.ask(alice, net::encode(net::CharacterCreate{"Brief"})).ok);
    rig.enter(alice, "Brief");
    rig.leave(alice);

    auto& back = rig.signIn("tok_alice");
    REQUIRE(back.has("Brief"));
    REQUIRE(rig.ask(back, net::encode(net::CharacterDelete{"brief"})).ok);
    const auto rows = rig.server->auditRows({"brief"}); // Stage 16 milestone 9: it outlives the character
    REQUIRE(rows.size() >= 2);
    CHECK(rows.front().kind == "deleted");
    CHECK(rows.back().kind == "created");
    CHECK_FALSE(back.has("Brief"));
    auto& bob = rig.signIn("tok_bob");
    CHECK(rig.ask(bob, net::encode(net::CharacterCreate{"Brief"})).ok);

    rig.stopServer(); // flushes the I/O thread
    persist::Database db;
    REQUIRE(db.open(rig.dir / "game.db"));
    CHECK(persist::store::listDeletedCharacters(db).empty()); // level 1: not kept
}

TEST_CASE("Lobby: a deleted character of level 10 or more is kept 30 days and can be restored")
{
    Rig rig;
    rig.startServer(12);
    auto& alice = rig.signIn("tok_alice");
    REQUIRE(rig.ask(alice, net::encode(net::CharacterCreate{"Veteran"})).ok);
    rig.enter(alice, "Veteran");
    rig.leave(alice);

    auto& back = rig.signIn("tok_alice");
    const auto* vet = back.entry("Veteran");
    REQUIRE(vet);
    CHECK(vet->level == 12);
    REQUIRE(rig.ask(back, net::encode(net::CharacterDelete{"veteran"})).ok);
    CHECK_FALSE(back.has("Veteran"));
    rig.stopServer();

    {
        persist::Database db;
        REQUIRE(db.open(rig.dir / "game.db"));
        auto kept = persist::store::listDeletedCharacters(db, "p_alice");
        REQUIRE(kept.size() == 1);
        CHECK(kept[0].name == "Veteran");
        CHECK(kept[0].level == 12);
        CHECK(kept[0].purgeAt - kept[0].deletedAt == 30 * 86400);
        CHECK(persist::store::listDeletedCharacters(db, "p_bob").empty());
        std::string err;
        REQUIRE_MESSAGE(persist::store::restoreDeletedCharacter(db, kept[0].id, &err), err);
        CHECK(persist::store::listDeletedCharacters(db).empty());
        const auto rec = persist::store::loadCharacter(db, "veteran");
        REQUIRE(rec);
        CHECK(rec->level == 12);
    }

    // Restored: Alice has it again after a restart.
    rig.startServer();
    auto& later = rig.signIn("tok_alice");
    const auto* restored = later.entry("Veteran");
    REQUIRE(restored);
    CHECK(restored->level == 12);
    rig.enter(later, "Veteran");
}

TEST_CASE("Lobby: an admin restores a deleted character while the server runs (milestone 14)")
{
    Rig rig;
    rig.startServer(12);
    auto& alice = rig.signIn("tok_alice");
    REQUIRE(rig.ask(alice, net::encode(net::CharacterCreate{"Old Pat"})).ok);
    rig.enter(alice, "Old Pat");
    rig.leave(alice);
    const auto restore = [&](const char* line)
    { return rig.server->runServerCommand(line); };
    CHECK_FALSE(restore("restore").ok);
    CHECK_FALSE(restore("restore Old Pat").ok); // not deleted
    rig.stopServer();
    rig.startServer(); // new characters are level 1 again, as Bob's below

    auto& back = rig.signIn("tok_alice");
    REQUIRE(rig.ask(back, net::encode(net::CharacterDelete{"old pat"})).ok);
    CHECK_FALSE(back.has("Old Pat"));
    CHECK_FALSE(restore("restore Nobody").ok);

    // Somebody has the name: refused, and the copy stays.
    auto& bob = rig.signIn("tok_bob");
    REQUIRE(rig.ask(bob, net::encode(net::CharacterCreate{"Old Pat"})).ok);
    CHECK_FALSE(restore("restore Old Pat").ok);
    REQUIRE(rig.ask(bob, net::encode(net::CharacterDelete{"old pat"})).ok); // level 1: not kept

    // Alice is on the select screen: it's back in her list, as it was, and plays.
    const auto r = restore("restore \"old PAT\"");
    CHECK(r.ok);
    CHECK(r.message == "Restored Old Pat (level 12)");
    REQUIRE(rig.pumpUntil(3.0, [&]
    { return back.has("Old Pat"); }));
    CHECK(back.entry("Old Pat")->level == 12);
    CHECK_FALSE(bob.has("Old Pat"));
    CHECK_FALSE(restore("restore Old Pat").ok); // once
    rig.enter(back, "Old Pat");
}

TEST_CASE("Lobby: deleted characters past their days are removed when the server starts")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_lobby_purge";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    persist::Database db;
    REQUIRE(db.open(dir / "game.db"));
    REQUIRE(persist::store::migrate(db));
    persist::AccountRecord a{"old", "Old", {}, {}, 1, 0, "p_x"};
    REQUIRE(persist::store::upsertAccount(db, a));
    REQUIRE(persist::store::archiveCharacter(db, "old", 100));
    REQUIRE(persist::store::listDeletedCharacters(db).size() == 1);
    // The name is in use: a restore is refused and the copy stays.
    std::string err;
    CHECK_FALSE(persist::store::restoreDeletedCharacter(db, persist::store::listDeletedCharacters(db)[0].id, &err));
    CHECK(persist::store::listDeletedCharacters(db).size() == 1);
    CHECK(persist::store::purgeDeletedCharacters(db, 99) == 0);
    CHECK(persist::store::purgeDeletedCharacters(db, 100) == 1);
    CHECK(persist::store::listDeletedCharacters(db).empty());
    db.close();
    std::filesystem::remove_all(dir);
}

TEST_CASE("Lobby: a character others depend on can't be deleted until the player settles it")
{
    Rig rig;
    rig.startServer();
    auto& alice = rig.signIn("tok_alice");
    REQUIRE(rig.ask(alice, net::encode(net::CharacterCreate{"Mira"})).ok);
    rig.enter(alice, "Mira");
    auto& bob = rig.signIn("tok_bob");
    REQUIRE(rig.ask(bob, net::encode(net::CharacterCreate{"Bolt"})).ok);
    rig.enter(bob, "Bolt");

    // Mira and Bolt make a party; Mira logs out still in it.
    const auto act = [&](LobbyClient& c, net::ActionKind kind, std::vector<i32> ints, std::vector<std::string> strs)
    {
        static u32 id = 1;
        net::PlayerAction a;
        a.requestId = id++;
        a.kind = kind;
        a.ints = std::move(ints);
        a.strs = std::move(strs);
        REQUIRE(c.conn.send(net::Channel::Control, net::encode(a)));
        rig.pumpUntil(1.0, []
        { return false; });
    };
    act(alice, net::ActionKind::PartyInvite, {}, {"Bolt"});
    act(bob, net::ActionKind::PartyRespond, {1}, {});
    rig.leave(alice);

    auto& back = rig.signIn("tok_alice");
    const auto r = rig.ask(back, net::encode(net::CharacterDelete{"mira"}));
    CHECK_FALSE(r.ok);
    CHECK(r.message.find("party") != std::string::npos);
    CHECK(back.has("Mira"));
}

TEST_CASE("Lobby: a name nobody has claimed (an imported character) goes to the first player to ask")
{
    Rig rig;
    {
        std::filesystem::create_directories(rig.dir);
        persist::Database db;
        REQUIRE(db.open(rig.dir / "game.db"));
        REQUIRE(persist::store::migrate(db));
        REQUIRE(persist::store::upsertAccount(db, {"oldtimer", "Oldtimer", "", "", 5, 0})); // no key, no owner
        REQUIRE(persist::store::upsertAccount(db, {"keyheld", "Keyheld", "ab", "cd", 5, 0}));  // a key file's
    }
    rig.startServer();
    auto& alice = rig.signIn("tok_alice");
    CHECK(alice.list->characters.empty());
    REQUIRE(rig.ask(alice, net::encode(net::CharacterCreate{"oldtimer"})).ok);
    CHECK(alice.has("Oldtimer")); // its own spelling kept
    CHECK(rig.ask(alice, net::encode(net::CharacterCreate{"Keyheld"})).reason == net::DisconnectReason::NameTaken);
    auto& bob = rig.signIn("tok_bob");
    CHECK(rig.ask(bob, net::encode(net::CharacterCreate{"Oldtimer"})).reason == net::DisconnectReason::NameTaken);
    rig.enter(alice, "Oldtimer");
}

TEST_CASE("Lobby: v32 messages carry the class, the look and each character's appearance")
{
    model::CharacterLook look;
    look.hair = 77;
    look.skinColor = 0x112233FFu;
    net::EntityAppearance a;
    a.id = 1;
    a.look = look;
    a.slots.push_back({2, 99, 1, {{5, 6}}});
    const auto blob = net::encode(a);

    const auto create = net::decodeCharacterCreate(net::encode(net::CharacterCreate{"Mira", "fighter", blob}));
    REQUIRE(create);
    CHECK(create->name == "Mira");
    CHECK(create->cls == "fighter");
    const auto back = net::decodeEntityAppearance(create->appearance);
    REQUIRE(back);
    REQUIRE(back->look);
    CHECK(*back->look == look);

    net::CharacterList list;
    list.maxSlots = 4;
    list.characters.push_back({"mira", "Mira", "fighter", 3, blob});
    list.characters.push_back({"bolt", "Bolt", "", 1, {}});
    const auto l = net::decodeCharacterList(net::encode(list));
    REQUIRE(l);
    REQUIRE(l->characters.size() == 2);
    CHECK(l->characters[0].appearance == blob);
    CHECK(l->characters[1].appearance.empty());
    const auto worn = net::decodeEntityAppearance(l->characters[0].appearance);
    REQUIRE(worn);
    REQUIRE(worn->slots.size() == 1);
    CHECK(worn->slots[0].gear == 99);
}

TEST_CASE("Lobby: a character made with a class and look starts with them, even after a restart")
{
    Rig rig;
    REQUIRE_FALSE(rig.content->combat.starters().empty());
    const std::string starter = rig.content->combat.starters().front()->id;
    REQUIRE_FALSE(rig.content->appearance.empty());
    const model::CharacterLook chosen = rig.content->appearance.randomLook("humanoid", 12345);
    const model::CharacterLook expected = rig.content->appearance.sanitize(chosen);
    net::EntityAppearance wear;
    wear.id = 1;
    wear.look = chosen;
    const auto lookOf = [](const net::CharacterEntry& e) -> std::optional<model::CharacterLook>
    {
        const auto a = net::decodeEntityAppearance(e.appearance);
        return a ? a->look : std::nullopt;
    };

    rig.startServer(3);
    auto& alice = rig.signIn("tok_alice");
    auto r = rig.ask(alice, net::encode(net::CharacterCreate{"Mira", "no_such_class", {}}));
    CHECK_FALSE(r.ok);
    CHECK(r.reason == net::DisconnectReason::BadMessage);
    r = rig.ask(alice, net::encode(net::CharacterCreate{"Mira", "fighter_path_that_is_not_a_starter", {}}));
    CHECK_FALSE(r.ok);
    REQUIRE(rig.ask(alice, net::encode(net::CharacterCreate{"Mira", starter, net::encode(wear)})).ok);
    const auto* mira = alice.entry("Mira");
    REQUIRE(mira);
    CHECK(mira->cls == starter); // what it will start as
    CHECK(mira->level == 3);
    REQUIRE(lookOf(*mira));
    CHECK(*lookOf(*mira) == expected);

    // The choice is kept across a restart, until the first entry.
    rig.stopServer();
    rig.startServer(3);
    auto& back = rig.signIn("tok_alice");
    mira = back.entry("Mira");
    REQUIRE(mira);
    CHECK(mira->cls == starter);
    REQUIRE(lookOf(*mira));
    CHECK(*lookOf(*mira) == expected);
    rig.enter(back, "Mira");
    REQUIRE(rig.pumpUntil(3.0, [&]
    { return rig.server->playerCount() == 1; }));
    rig.leave(back);

    // Played once: the saved character has them.
    auto& later = rig.signIn("tok_alice");
    mira = later.entry("Mira");
    REQUIRE(mira);
    CHECK(mira->cls == starter);
    REQUIRE(lookOf(*mira));
    CHECK(*lookOf(*mira) == expected);
    rig.stopServer();
    persist::Database db;
    REQUIRE(db.open(rig.dir / "game.db"));
    const auto rec = persist::store::loadCharacter(db, "mira");
    REQUIRE(rec);
    CHECK(rec->cls == starter);
    CHECK_FALSE(rec->lookJson.empty());
    CHECK(persist::store::meta(db, "start_choices").value_or("{}") == "{}");
}

TEST_CASE("Lobby: a key file's character is claimed once, with its key, and keeps everything")
{
    std::array<u8, net::kAccountKeySize> right{}, wrong{};
    right.fill(0x5A);
    wrong.fill(0x5B);
    Rig rig;
    {
        std::filesystem::create_directories(rig.dir);
        persist::Database db;
        REQUIRE(db.open(rig.dir / "game.db"));
        REQUIRE(persist::store::migrate(db));
        for (const auto& [key, display] : {std::pair{"veteran", "Veteran"}, std::pair{"second", "Second"}})
        {
            REQUIRE(persist::store::upsertAccount(db, {key, display, persist::hashAccountKey("00ff", right), "00ff", 5, 0}));
            persist::store::SaveRow row{key, {}, true};
            row.character.cls = "fighter";
            row.character.level = 17;
            row.character.gold = 4321;
            row.character.inventorySaved = true;
            REQUIRE(persist::store::saveCharacters(db, std::span(&row, 1)));
        }
        REQUIRE(persist::store::upsertAccount(db, {"import", "Import", "", "", 5, 0})); // no key, no owner
    }
    const auto claim = [](const std::string& name, const auto& key)
    { return net::encode(net::CharacterClaim{name, key}); };
    rig.startServer(1, 1); // one character each
    {
        auto& alice = rig.signIn("tok_alice");
        CHECK(alice.list->characters.empty());
        CHECK(rig.ask(alice, claim("Nobody", right)).reason == net::DisconnectReason::BadMessage);
        CHECK(rig.ask(alice, claim("Import", right)).reason == net::DisconnectReason::BadMessage);
        CHECK(rig.ask(alice, claim("Veteran", wrong)).reason == net::DisconnectReason::NameTaken);
        CHECK(rig.ask(alice, claim("Veteran", std::array<u8, net::kAccountKeySize>{})).reason == net::DisconnectReason::NameTaken);
        CHECK_FALSE(alice.has("Veteran"));

        REQUIRE(rig.ask(alice, claim("vETERAN", right)).ok); // any spelling; its own is kept
        const auto* e = alice.entry("Veteran");
        REQUIRE(e);
        CHECK(e->level == 17);
        CHECK(e->cls == "fighter");
        CHECK(rig.ask(alice, claim("Veteran", right)).reason == net::DisconnectReason::BadMessage); // already hers
        CHECK(rig.ask(alice, claim("Second", right)).reason == net::DisconnectReason::CharacterLimit);

        // The key opens it no more, for another player either.
        auto& bob = rig.signIn("tok_bob");
        CHECK(rig.ask(bob, claim("Veteran", right)).reason == net::DisconnectReason::NameTaken);
        CHECK_FALSE(bob.has("Veteran"));
        rig.enter(alice, "Veteran");
    }
    rig.stopServer();
    {
        persist::Database db;
        REQUIRE(db.open(rig.dir / "game.db"));
        const auto rec = persist::store::loadCharacter(db, "veteran");
        REQUIRE(rec);
        CHECK(rec->gold == 4321);
        for (const auto& a : persist::store::loadAccounts(db))
        {
            CHECK(a.ownerPlayerId == (a.key == "veteran" ? "p_alice" : ""));
            CHECK(a.keyHash.empty() == (a.key != "second"));
        }
    }

    // Back in key mode: the old key is refused for the moved character, and still opens the other.
    rig.startServer(1, 1, sim::AuthMode::Key);
    const auto tryKey = [&](const std::string& name)
    {
        rig.clients.push_back(std::make_unique<LobbyClient>());
        auto& c = rig.clients.back()->conn;
        net::ClientHello hello;
        hello.contentHash = rig.content->contentHash;
        hello.playerName = name;
        hello.streamRadius = 2;
        hello.accountKey = right;
        REQUIRE(c.connect("127.0.0.1", kPort, hello));
        REQUIRE(rig.pumpUntil(8.0, [&]
        { return c.state() == net::ConnectionState::Connected || c.state() == net::ConnectionState::Rejected; }));
        return c.rejection() ? c.rejection()->reason : net::DisconnectReason::Unknown;
    };
    CHECK(tryKey("Veteran") == net::DisconnectReason::NameTaken);
    CHECK(tryKey("Second") == net::DisconnectReason::Unknown);
}

TEST_CASE("Lobby: the v33 claim message round-trips and refuses a wrong length")
{
    net::CharacterClaim m{"Veteran", {}};
    for (size_t i = 0; i < m.accountKey.size(); ++i) m.accountKey[i] = static_cast<u8>(i * 7);
    auto p = net::encode(m);
    CHECK(net::peekType(p) == net::MessageType::CharacterClaim);
    const auto d = net::decodeCharacterClaim(p);
    REQUIRE(d);
    CHECK(d->name == m.name);
    CHECK(d->accountKey == m.accountKey);
    p.push_back(0);
    CHECK_FALSE(net::decodeCharacterClaim(p));
    p.resize(p.size() - 2);
    CHECK_FALSE(net::decodeCharacterClaim(p));
}

TEST_CASE("Lobby: a ban covers the account in the lobby and at the next login, and the claim (milestone 8)")
{
    Rig rig;
    rig.startServer();
    auto& alice = rig.signIn("tok_alice");
    REQUIRE(rig.ask(alice, net::encode(net::CharacterCreate{"Mira"})).ok);
    REQUIRE(rig.ask(alice, net::encode(net::CharacterCreate{"Nell"})).ok);
    REQUIRE(rig.server->runServerCommand("ban Mira 2 spam").ok); // choosing a character: let go at once
    REQUIRE(rig.pumpUntil(5.0, [&]
    { return alice.conn.state() == net::ConnectionState::Rejected; }));
    CHECK(alice.conn.rejection()->reason == net::DisconnectReason::Banned);

    // The account is banned, not the character: signing in again is refused before the lobby.
    rig.clients.clear();
    rig.clients.push_back(std::make_unique<LobbyClient>());
    auto& again = *rig.clients.back();
    net::ClientHello hello;
    hello.contentHash = rig.content->contentHash;
    hello.playerName = "ignored";
    hello.sessionToken = "tok_alice";
    REQUIRE(again.conn.connect("127.0.0.1", kPort, hello));
    REQUIRE(rig.pumpUntil(5.0, [&]
    { return again.conn.state() == net::ConnectionState::Rejected; }));
    CHECK(again.conn.rejection()->reason == net::DisconnectReason::Banned);
    CHECK(again.conn.rejection()->message.find("spam") != std::string::npos);
    CHECK(!again.list);

    REQUIRE(rig.server->runServerCommand("unban Nell").ok); // either character names the account
    CHECK(rig.signIn("tok_alice").has("Mira"));
}
