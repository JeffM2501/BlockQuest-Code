// Stage 6A over real ENet (docs/SOCIAL.md): chat, parties (shared XP, entering a dungeon
// together), trades, merchants and duels.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/script/ScriptHost.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"

#include <glm/geometric.hpp>

#include <functional>
#include <memory>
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

    explicit Harness(u16 p, bool portal = false) : port(p)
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
        cfg.devVendors = true;
        cfg.starterKit = sim::demoStarterKit();
        cfg.vfs = &assets.vfs;
        if (portal) cfg.dungeonPortal = "crypt";
        cfg.portalWindow = 1.5;
        cfg.instanceLinger = 1.0;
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
    void settle(double s)
    {
        pumpUntil(s, []
        {
            return false;
        });
    }
    net::ActionResult act(sim::BotClient& b, net::ActionKind kind, std::vector<i32> ints = {}, std::vector<std::string> strs = {})
    {
        const u32 id = b.sendAction(kind, std::move(ints), std::move(strs));
        REQUIRE(pumpUntil(5.0, [&]
        { return b.result(id).has_value(); }));
        settle(0.2);
        return *b.result(id);
    }
    bool connectAll()
    {
        return pumpUntil(10.0, [&]
        {
            for (auto& b : bots)
                if (!b->connected() || !b->character() || !b->haveInventory()) return false;
            return true;
        });
    }
};

size_t count(const sim::BotClient& b, net::ChatChannel ch, const std::string& text)
{
    size_t n = 0;
    for (const auto& m : b.chat()) n += m.channel == ch && m.text.find(text) != std::string::npos ? 1 : 0;
    return n;
}

int slotOf(const Inventory& inv, const std::string& item)
{
    for (int i = 0; i < kInventorySlots; ++i)
        if (const auto* s = std::get_if<ItemStack>(&inv.at(i)); s && s->item == item) return i;
    return -1;
}

} // namespace

TEST_CASE("Social messages: chat sanitizing")
{
    CHECK(net::sanitizeChat("  hello  ") == "hello");
    CHECK(net::sanitizeChat("a\x01"
                            "b\tc") == "ab c");
    CHECK(net::sanitizeChat("caf\xC3\xA9") == "caf\xC3\xA9");             // é kept
    CHECK(net::sanitizeChat("bad\xC3(") == "bad(");                       // broken sequence dropped
    CHECK(net::sanitizeChat("\xC0\xAF") == "");                           // overlong '/'
    CHECK(net::sanitizeChat("x\xE2\x80\xAEy") == "xy");                   // bidi override stripped
    CHECK(net::sanitizeChat(std::string(500, 'z')).size() == net::kMaxChatLength);
    std::string emoji;
    for (int i = 0; i < 60; ++i) emoji += "\xF0\x9F\x98\x80";             // 4-byte characters
    const auto cut = net::sanitizeChat(emoji);
    CHECK(cut.size() == 200);                                              // never half a character
    CHECK(net::sanitizeChat("   ").empty());
}

TEST_CASE("Social messages: v8 round trips and garbage")
{
    using namespace net;
    auto cs = decodeChatSend(encode(ChatSend{ChatChannel::Whisper, "Bob", "hi there"}));
    REQUIRE(cs);
    CHECK(cs->target == "Bob");
    CHECK(cs->text == "hi there");
    Packet sys = encode(ChatSend{ChatChannel::Say, "", "x"});
    sys[1] = static_cast<u8>(ChatChannel::System);
    CHECK_FALSE(decodeChatSend(sys)); // clients can't send System

    auto cm = decodeChatMessage(encode(ChatMessage{ChatChannel::Party, "Ann", "", 7, "go"}));
    REQUIRE(cm);
    CHECK(cm->fromEntity == 7);

    PartyState ps{3, {{"Ann", 5, true, true, false, 9, 123, 200}, {"Bob", 0, false, false, true, 4, 0, 255}}};
    auto pd = decodePartyState(encode(ps));
    REQUIRE(pd);
    REQUIRE(pd->members.size() == 2);
    CHECK(pd->members[0].leader);
    CHECK_FALSE(pd->members[1].online);
    CHECK(pd->members[1].inDungeon);
    ps.members[1].leader = true; // two leaders
    CHECK_FALSE(decodePartyState(encode(ps)));
    CHECK(decodePartyState(encode(PartyState{})));

    TradeState ts;
    ts.phase = TradePhase::Open;
    ts.partner = "Bob";
    ts.mine.gold = 12;
    ts.mine.items = {ItemStack{"oak_log", "", 5}};
    ts.mine.slots = {3};
    ts.theirs.accepted = true;
    auto td = decodeTradeState(encode(ts));
    REQUIRE(td);
    CHECK(td->mine.gold == 12);
    CHECK(td->mine.slots == std::vector<i32>{3});
    CHECK(td->theirs.accepted);

    VendorStock vs;
    vs.vendor = 9;
    vs.name = "Trader";
    vs.items = {{ItemStack{"coal", "", 8}, 24, -1}};
    vs.buyback = {{ItemStack{"hide", "", 2}, 3}};
    vs.buys = {"material"};
    vs.sellRate = 0.3f;
    auto vd = decodeVendorStock(encode(vs));
    REQUIRE(vd);
    CHECK(vd->items[0].price == 24);
    CHECK(vd->buys == std::vector<std::string>{"material"});

    auto dd = decodeDuelState(encode(DuelState{DuelPhase::Active, "Bob", 4, {1, 2, 3}, 40.0f, 170.0f}));
    REQUIRE(dd);
    CHECK(dd->phase == DuelPhase::Active);
    CHECK(dd->radius == 40.0f);

    for (const Packet& good : {encode(ts), encode(vs), encode(ps), encode(DuelState{})})
    {
        for (size_t cut = 1; cut < good.size(); ++cut)
        {
            Packet bad(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(cut));
            CHECK_FALSE((decodeTradeState(bad) || decodeVendorStock(bad) || decodePartyState(bad) || decodeDuelState(bad)));
        }
    }
}

TEST_CASE("Social loopback: chat channels, whispers, mutes and the OnChat hook")
{
    Harness h(27250);
    auto& a = h.addBot("Ann", {0.5f, 0.5f});
    auto& b = h.addBot("Bob", {2.5f, 0.5f});
    auto& c = h.addBot("Cid", {200.5f, 200.5f});
    REQUIRE(h.connectAll());

    a.sendChat(net::ChatChannel::Say, "hello near");
    REQUIRE(h.pumpUntil(3.0, [&]
    { return count(b, net::ChatChannel::Say, "hello near") == 1; }));
    CHECK(count(a, net::ChatChannel::Say, "hello near") == 1); // you hear yourself
    h.settle(0.3);
    CHECK(count(c, net::ChatChannel::Say, "hello near") == 0); // 30 m

    a.sendChat(net::ChatChannel::World, "hello world");
    REQUIRE(h.pumpUntil(3.0, [&]
    { return count(c, net::ChatChannel::World, "hello world") == 1; }));

    a.sendChat(net::ChatChannel::Whisper, "psst", "cid");
    REQUIRE(h.pumpUntil(3.0, [&]
    { return count(c, net::ChatChannel::Whisper, "psst") == 1 && count(a, net::ChatChannel::Whisper, "psst") == 1; }));
    CHECK(count(b, net::ChatChannel::Whisper, "psst") == 0);
    a.sendChat(net::ChatChannel::Whisper, "anyone?", "Nobody");
    REQUIRE(h.pumpUntil(3.0, [&]
    { return count(a, net::ChatChannel::System, "Nobody is not online") == 1; }));
    a.sendChat(net::ChatChannel::Party, "team?");
    REQUIRE(h.pumpUntil(3.0, [&]
    { return count(a, net::ChatChannel::System, "not in a party") == 1; }));

    // Lua can rewrite or drop messages.
    REQUIRE(h.server->scripts());
    auto err = h.server->scripts()->runString(R"(
        bq.events.on("OnChat", function(e)
            if e.text:find("spoiler") then e.drop = true end
            e.text = e.text:gsub("darn", "d**n")
        end))");
    REQUIRE_MESSAGE(!err, *err);
    b.sendChat(net::ChatChannel::Say, "darn it");
    b.sendChat(net::ChatChannel::Say, "big spoiler here");
    REQUIRE(h.pumpUntil(3.0, [&]
    { return count(a, net::ChatChannel::Say, "d**n it") == 1; }));
    h.settle(0.3);
    CHECK(count(a, net::ChatChannel::Say, "spoiler") == 0);

    // Spamming mutes: Cid (who hasn't spoken) sends 8 at once.
    for (int i = 0; i < 8; ++i) c.sendChat(net::ChatChannel::World, "spam " + std::to_string(i));
    REQUIRE(h.pumpUntil(3.0, [&]
    { return count(c, net::ChatChannel::System, "too fast") == 1; }));
    h.settle(0.3);
    CHECK(count(a, net::ChatChannel::World, "spam") == 5);
    c.sendChat(net::ChatChannel::World, "still muted?"); // the 7th, 8th and this one are refused
    REQUIRE(h.pumpUntil(3.0, [&]
    { return count(c, net::ChatChannel::System, "more seconds") == 3; }));
}

TEST_CASE("Social loopback: parties share XP, change leader and enter a dungeon together")
{
    Harness h(27251, true);
    auto& a = h.addBot("Lead", {-7.5f, 14.5f});
    auto& b = h.addBot("Mate", {-6.5f, 14.5f});
    auto& c = h.addBot("Late", {-5.5f, 15.5f});
    REQUIRE(h.connectAll());
    h.settle(1.5); // the dev portal gets built once its column loads

    CHECK_FALSE(h.act(a, net::ActionKind::PartyInvite, {}, {"Nobody"}).ok);
    CHECK(h.act(a, net::ActionKind::PartyInvite, {}, {"mate"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.partyInvite().has_value(); }));
    CHECK(b.partyInvite()->from == "Lead");
    CHECK(h.act(b, net::ActionKind::PartyRespond, {1}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.party() && b.party() && a.party()->members.size() == 2; }));
    CHECK(a.party()->members[0].name == "Lead");
    CHECK(a.party()->members[0].leader);
    CHECK_FALSE(h.act(c, net::ActionKind::PartyInvite, {}, {"Lead"}).ok); // already in a party
    CHECK_FALSE(h.act(b, net::ActionKind::PartyInvite, {}, {"Late"}).ok); // only the leader invites

    // Party chat reaches members only.
    b.sendChat(net::ChatChannel::Party, "ready");
    REQUIRE(h.pumpUntil(3.0, [&]
    { return count(a, net::ChatChannel::Party, "ready") == 1; }));
    CHECK(count(c, net::ChatChannel::Party, "ready") == 0);

    // Shared XP: Lead kills a brute; Mate, nearby, gets the XP too without touching it.
    CHECK(h.act(a, net::ActionKind::ChooseClass, {}, {"fighter"}).ok);
    CHECK(h.act(b, net::ActionKind::ChooseClass, {}, {"healer"}).ok);
    const net::NetId brute = h.server->spawnCreature("brute", a.position() + glm::vec3(0.0f, 0.5f, -6.0f));
    REQUIRE(brute);
    h.settle(0.3);
    h.server->debugKill(brute, a.entityId());
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.character()->xp > 0 && b.character()->xp > 0; }));
    CHECK(c.character()->xp == 0);

    // The leader walks into the portal: the party goes in together.
    const glm::vec3 portal{-7.5f, 0.0f, 8.5f};
    a.setGoal(portal);
    REQUIRE(h.pumpUntil(8.0, [&]
    { return a.portalGroup().has_value() && b.portalGroup().has_value(); }));
    CHECK(b.portalGroup()->members == 2);
    REQUIRE(h.pumpUntil(8.0, [&]
    { return a.realm() != 0 && b.realm() != 0; }));
    a.setGoal(std::nullopt);
    CHECK(a.realm() == b.realm());
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.party()->members[1].inDungeon; }));

    // A latecomer who joins the party and steps into the portal goes straight to them.
    CHECK(h.act(a, net::ActionKind::PartyInvite, {}, {"Late"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return c.partyInvite().has_value(); }));
    CHECK(h.act(c, net::ActionKind::PartyRespond, {1}).ok);
    c.setGoal(portal);
    REQUIRE(h.pumpUntil(10.0, [&]
    { return c.realm() != 0; }));
    c.setGoal(std::nullopt);
    CHECK(c.realm() == a.realm());

    // Leadership: promote, then the new leader removes the old one; leaving a pair disbands it.
    CHECK_FALSE(h.act(b, net::ActionKind::PartyKick, {}, {"Lead"}).ok);
    CHECK(h.act(a, net::ActionKind::PartyPromote, {}, {"Mate"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.party() && b.party()->members[1].leader; }));
    CHECK(h.act(b, net::ActionKind::PartyKick, {}, {"Lead"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return !a.party() && b.party() && b.party()->members.size() == 2; }));
    CHECK(h.act(c, net::ActionKind::PartyLeave).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return !b.party() && !c.party(); }));
}

TEST_CASE("Social loopback: trades swap atomically and reset on any change")
{
    Harness h(27252);
    auto& a = h.addBot("Seller", {0.5f, 0.5f});
    auto& b = h.addBot("Buyer", {1.5f, 0.5f});
    auto& far = h.addBot("Faraway", {60.5f, 0.5f});
    REQUIRE(h.connectAll());
    h.server->debugGiveGold(b.entityId(), 500);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.gold() == 500; }));

    CHECK_FALSE(h.act(a, net::ActionKind::TradeRequest, {}, {"Faraway"}).ok); // too far
    CHECK(h.act(a, net::ActionKind::TradeRequest, {}, {"Buyer"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.trade() && b.trade()->phase == net::TradePhase::Incoming; }));
    CHECK(h.act(b, net::ActionKind::TradeRespond, {1}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.trade() && a.trade()->phase == net::TradePhase::Open; }));

    const int logs = slotOf(a.inventory(), "oak_log");
    REQUIRE(logs >= 0);
    const u32 logCount = std::get<ItemStack>(a.inventory().at(logs)).count;
    const u32 buyerLogs = b.inventory().count("oak_log");
    CHECK_FALSE(h.act(b, net::ActionKind::TradeOffer, {900}).ok); // more gold than Buyer has
    CHECK(h.act(a, net::ActionKind::TradeOffer, {0, logs}).ok);
    CHECK(h.act(b, net::ActionKind::TradeOffer, {120}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.trade()->theirs.items.size() == 1 && a.trade()->theirs.gold == 120; }));
    CHECK(h.act(a, net::ActionKind::TradeAccept).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.trade()->theirs.accepted; }));
    // Buyer changes the offer: Seller's accept is cleared.
    CHECK(h.act(b, net::ActionKind::TradeOffer, {100}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return !b.trade()->theirs.accepted && a.trade()->theirs.gold == 100; }));
    CHECK(h.act(a, net::ActionKind::TradeAccept).ok);
    CHECK(h.act(b, net::ActionKind::TradeAccept).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.trade() && b.trade()->phase == net::TradePhase::Closed; }));
    CHECK(b.trade()->message == "Trade complete");
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.gold() == 100 && b.gold() == 400; }));
    CHECK(b.inventory().count("oak_log") == buyerLogs + logCount);
    CHECK(slotOf(a.inventory(), "oak_log") == -1);

    // Part of a stack (v9): Seller gives 3 coal and keeps the rest.
    const int coal = slotOf(a.inventory(), "coal");
    REQUIRE(coal >= 0);
    const u32 coalHave = std::get<ItemStack>(a.inventory().at(coal)).count;
    REQUIRE(coalHave > 3);
    const u32 buyerCoal = b.inventory().count("coal");
    CHECK(h.act(a, net::ActionKind::TradeRequest, {}, {"Buyer"}).ok);
    CHECK(h.act(b, net::ActionKind::TradeRespond, {1}).ok);
    CHECK(h.act(a, net::ActionKind::TradeOffer, {0, coal, 3}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.trade() && b.trade()->theirs.items.size() == 1 && std::get<ItemStack>(b.trade()->theirs.items[0]).count == 3; }));
    CHECK(a.trade()->mine.counts == std::vector<u32>{3});
    CHECK(h.act(a, net::ActionKind::TradeAccept).ok);
    CHECK(h.act(b, net::ActionKind::TradeAccept).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.inventory().count("coal") == buyerCoal + 3; }));
    CHECK(a.inventory().count("coal") == coalHave - 3);

    // Walking apart cancels a trade.
    CHECK(h.act(a, net::ActionKind::TradeRequest, {}, {"Buyer"}).ok);
    CHECK(h.act(b, net::ActionKind::TradeRespond, {1}).ok);
    h.server->debugTeleport(b.entityId(), b.position() + glm::vec3(20.0f, 0.0f, 0.0f));
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.trade() && a.trade()->phase == net::TradePhase::Closed; }));
    CHECK(a.trade()->message == "Out of range");
    (void)far;
}

TEST_CASE("Social loopback: merchants buy, sell and buy back for gold")
{
    Harness h(27253);
    auto& a = h.addBot("Shopper", {-6.5f, 2.5f}); // the dev trader stands at (-6.5, 4.5)
    REQUIRE(h.connectAll());
    REQUIRE(h.pumpUntil(5.0, [&]
    { return h.server->vendors().size() == 3; }));
    net::NetId trader = 0;
    for (net::NetId v : h.server->vendors())
        if (const sim::Combatant* c = h.server->combatantOf(v); c && std::abs(c->position.x + 6.5f) < 0.6f) trader = v;
    REQUIRE(trader);
    CHECK(h.server->combatantOf(trader)->npc);

    // Merchants can't be hurt.
    h.settle(0.5);
    const double hp = h.server->combatantOf(trader)->vitals.health;
    CHECK(h.act(a, net::ActionKind::ChooseClass, {}, {"fighter"}).ok);
    a.setYaw(0.0f);
    h.settle(1.2);

    CHECK(h.act(a, net::ActionKind::VendorOpen, {static_cast<i32>(trader)}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.vendor().has_value(); }));
    CHECK(a.vendor()->name == "Outpost Trader");
    REQUIRE(!a.vendor()->items.empty());

    // No gold: can't buy. Sell first.
    CHECK_FALSE(h.act(a, net::ActionKind::VendorBuy, {static_cast<i32>(trader), 0, 1}).ok);
    const int hides = slotOf(a.inventory(), "hide");
    REQUIRE(hides >= 0);
    const u32 n = std::get<ItemStack>(a.inventory().at(hides)).count;
    const auto sold = h.act(a, net::ActionKind::VendorSell, {static_cast<i32>(trader), hides, 0});
    REQUIRE_MESSAGE(sold.ok, sold.message);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.gold() > 0; }));
    const u64 earned = a.gold();
    CHECK(earned == n * std::max<u64>(1, static_cast<u64>(2 * 0.3))); // hide: value 2 x sell rate 0.3 -> 1 each
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.vendor()->buyback.size() == 1; }));
    const int runes = slotOf(a.inventory(), "rune_swift");
    if (runes >= 0) CHECK_FALSE(h.act(a, net::ActionKind::VendorSell, {static_cast<i32>(trader), runes, 1}).ok); // doesn't buy runes

    // Buy back, then buy something with the rest.
    CHECK(h.act(a, net::ActionKind::VendorBuyback, {static_cast<i32>(trader), 0}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.inventory().count("hide") == n && a.gold() == 0; }));
    h.server->debugGiveGold(a.entityId(), 1000);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.gold() == 1000; }));
    const u32 coalBefore = a.inventory().count("coal");
    size_t coalIdx = 0;
    for (size_t i = 0; i < a.vendor()->items.size(); ++i)
        if (std::get<ItemStack>(a.vendor()->items[i].item).item == "coal") coalIdx = i;
    const u32 price = a.vendor()->items[coalIdx].price;
    CHECK(h.act(a, net::ActionKind::VendorBuy, {static_cast<i32>(trader), static_cast<i32>(coalIdx), 2}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.inventory().count("coal") == coalBefore + 16; }));
    CHECK(a.gold() == 1000 - 2 * price);
    CHECK(h.server->combatantOf(trader)->vitals.health == hp);

    // Walking away closes the window.
    h.server->debugTeleport(a.entityId(), a.position() + glm::vec3(0.0f, 0.0f, -12.0f));
    REQUIRE(h.pumpUntil(3.0, [&]
    { return !a.vendor().has_value(); }));
    CHECK_FALSE(h.act(a, net::ActionKind::VendorBuy, {static_cast<i32>(trader), 0, 1}).ok);
}

TEST_CASE("Social loopback: duels hurt only the duellists and end at 1 health")
{
    Harness h(27254);
    auto& a = h.addBot("Duelist", {0.5f, 0.5f});
    auto& b = h.addBot("Rival", {0.5f, -1.5f});
    auto& c = h.addBot("Bystander", {2.5f, -1.5f});
    REQUIRE(h.connectAll());
    REQUIRE(h.pumpUntil(20.0, [&]
    { return h.server->world().columnReadyAt(a.position().x, a.position().z); }));
    for (auto* x : {&a, &b, &c}) CHECK(h.act(*x, net::ActionKind::ChooseClass, {}, {"fighter"}).ok);
    a.setYaw(0.0f); // facing -z: Rival
    h.settle(1.2);
    auto strikeAt = [&](sim::BotClient& from, const sim::BotClient& to)
    {
        const glm::vec3 eye = from.position() + glm::vec3(0.0f, 1.6f, 0.0f);
        const glm::vec3 dir = glm::normalize(to.position() + glm::vec3(0.0f, 1.0f, 0.0f) - eye);
        return from.sendCast("strike", eye, dir, to.entityId());
    };
    auto hurt = [&](const sim::BotClient& who)
    { return h.server->combatantOf(who.entityId())->vitals.health < h.server->combatantOf(who.entityId())->vitals.maxHealth; };

    // Before a duel players can't hurt each other.
    strikeAt(a, b);
    h.settle(1.2);
    CHECK_FALSE(hurt(b));

    CHECK(h.act(a, net::ActionKind::DuelRequest, {}, {"Rival"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.duel().phase == net::DuelPhase::Incoming; }));
    CHECK(h.act(b, net::ActionKind::DuelRespond, {1}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.duel().phase == net::DuelPhase::Countdown; }));
    REQUIRE(h.pumpUntil(5.0, [&]
    { return a.duel().phase == net::DuelPhase::Active && b.duel().phase == net::DuelPhase::Active; }));

    // Now Duelist's strikes land on Rival, but not on the bystander.
    strikeAt(a, c);
    h.settle(1.2);
    CHECK_FALSE(hurt(c));
    strikeAt(a, b);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return hurt(b); }));

    // Rival at the brink: the next hit ends the duel at 1 health instead of killing.
    h.server->combatantOf(b.entityId())->vitals.health = 1.5;
    h.settle(1.2);
    strikeAt(a, b);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.duel().phase == net::DuelPhase::None; }));
    CHECK(h.server->combatantOf(b.entityId())->alive());
    CHECK(h.server->combatantOf(b.entityId())->vitals.health == doctest::Approx(1.0));
    REQUIRE(h.pumpUntil(3.0, [&]
    { return count(c, net::ChatChannel::System, "wins") == 0 && count(a, net::ChatChannel::System, "Duelist wins") == 1; }));
    h.settle(1.2);
    strikeAt(a, b); // over: no more damage
    h.settle(1.0);
    CHECK(h.server->combatantOf(b.entityId())->vitals.health >= 1.0);

    // Forfeit, and walking out of the ring.
    CHECK(h.act(a, net::ActionKind::DuelRequest, {}, {"Rival"}).ok);
    CHECK(h.act(b, net::ActionKind::DuelRespond, {1}).ok);
    REQUIRE(h.pumpUntil(5.0, [&]
    { return a.duel().phase == net::DuelPhase::Active; }));
    CHECK(h.act(b, net::ActionKind::DuelForfeit).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return count(a, net::ChatChannel::System, "Rival forfeited") == 1; }));
    CHECK(h.act(a, net::ActionKind::DuelRequest, {}, {"Rival"}).ok);
    CHECK(h.act(b, net::ActionKind::DuelRespond, {1}).ok);
    REQUIRE(h.pumpUntil(5.0, [&]
    { return a.duel().phase == net::DuelPhase::Active; }));
    h.server->debugTeleport(b.entityId(), b.position() + glm::vec3(50.0f, 0.0f, 0.0f));
    REQUIRE(h.pumpUntil(3.0, [&]
    { return count(a, net::ChatChannel::System, "left the ring") == 1; }));
}
