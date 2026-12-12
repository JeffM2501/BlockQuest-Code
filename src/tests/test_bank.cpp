// Personal bank (Stage 9; docs/ITEMS_AND_CRAFTING.md#bank): moving between slots, the BankState
// message, saving bank rows and tabs (schema v5), and over real ENet a banker who opens the bank,
// deposits and withdrawals, tab purchases and the window closing when the player walks away.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/items/Bank.h"
#include "bq/net/ItemMessages.h"
#include "bq/persist/CharacterStore.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"

#include <cmath>
#include <filesystem>
#include <functional>
#include <memory>
#include <thread>

using namespace bq;

namespace
{

const ItemDatabase& shippedItems()
{
    static const std::optional<GameContent> content = []
    {
        static vfs::AssetSystem assets;
        REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
        std::string err;
        auto c = loadGameContent(assets.vfs, &err);
        REQUIRE_MESSAGE(c, err);
        return c;
    }();
    return content->items;
}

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
    std::filesystem::path dataDir; // set: a persistent server (restart() keeps the saves)

    explicit Harness(u16 p, std::filesystem::path dir = {}) : port(p), dataDir(std::move(dir))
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
        cfg.devVendors = true;
        cfg.starterKit = sim::demoStarterKit();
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
    net::ActionResult act(sim::BotClient& b, net::ActionKind kind, std::vector<i32> ints = {})
    {
        const u32 id = b.sendAction(kind, std::move(ints), {});
        REQUIRE(pumpUntil(5.0, [&]
        { return b.result(id).has_value(); }));
        pumpUntil(0.15, []
        { return false; });
        return *b.result(id);
    }
};

int slotOf(const Inventory& inv, const std::string& item)
{
    for (int i = 0; i < kInventorySlots; ++i)
        if (const auto* st = std::get_if<ItemStack>(&inv.at(i)); st && st->item == item) return i;
    return -1;
}

int firstEmpty(const Inventory& inv)
{
    for (int i = 0; i < kInventorySlots; ++i)
        if (std::holds_alternative<std::monostate>(inv.at(i))) return i;
    return -1;
}

u32 bankCount(const net::BankState& b, const std::string& item)
{
    u32 n = 0;
    for (const auto& s : b.slots)
        if (const auto* st = std::get_if<ItemStack>(&s.content); st && st->item == item) n += st->count;
    return n;
}

} // namespace

TEST_CASE("bank: moving contents, tabs, and the BankState message")
{
    const ItemDatabase& db = shippedItems();
    SlotContent a = ItemStack{"coal", "", 10}, b;
    // Split into an empty slot, then merge back.
    CHECK(moveContents(a, b, 4, db).empty());
    CHECK(std::get<ItemStack>(a).count == 6);
    CHECK(std::get<ItemStack>(b).count == 4);
    CHECK(moveContents(b, a, 0, db).empty());
    CHECK(std::get<ItemStack>(a).count == 10);
    CHECK(std::holds_alternative<std::monostate>(b));
    // Merging stops at the max stack.
    const u32 max = db.maxStack("coal");
    SlotContent full = ItemStack{"coal", "", max - 3};
    CHECK(moveContents(a, full, 0, db).empty());
    CHECK(std::get<ItemStack>(full).count == max);
    CHECK(std::get<ItemStack>(a).count == 7);
    CHECK_FALSE(moveContents(a, full, 0, db).empty()); // that stack is full
    // Different things swap, whole stacks only.
    SlotContent logs = ItemStack{"oak_log", "", 5};
    CHECK_FALSE(moveContents(a, logs, 2, db).empty());
    CHECK(moveContents(a, logs, 0, db).empty());
    CHECK(std::get<ItemStack>(a).item == "oak_log");
    CHECK(std::get<ItemStack>(logs).item == "coal");
    SlotContent empty;
    CHECK_FALSE(moveContents(empty, a, 0, db).empty());

    Bank bank;
    CHECK(bank.tabs() == kBankStartTabs);
    CHECK(bank.slots() == 72);
    CHECK(bank.isBank(kBankBase + 71));
    CHECK_FALSE(bank.isBank(kBankBase + 72));
    bank.setTabs(9);
    CHECK(bank.tabs() == kBankMaxTabs);
    CHECK(bank.isBank(kBankBase + 143));

    net::BankState st;
    st.banker = 42;
    st.tabs = 3;
    st.maxTabs = 4;
    st.nextTabPrice = 2500;
    st.slots = {{kBankBase + 0, ItemStack{"coal", "", 12}}, {kBankBase + 100, ItemStack{"oak_log", "", 3}}};
    const auto d = net::decodeBankState(net::encode(st));
    REQUIRE(d);
    CHECK(d->banker == 42);
    CHECK(d->tabs == 3);
    CHECK(d->nextTabPrice == 2500);
    REQUIRE(d->slots.size() == 2);
    CHECK(d->slots[1].ref == kBankBase + 100);
    CHECK(std::get<ItemStack>(d->slots[1].content).count == 3);
    st.tabs = 2; // slot 100 is past two tabs: refused
    CHECK_FALSE(net::decodeBankState(net::encode(st)));
}

TEST_CASE("bank: tabs and bank rows are saved with the character (schema v5)")
{
    persist::Database db;
    REQUIRE(db.open(":memory:"));
    REQUIRE(persist::store::migrate(db));
    CHECK(db.userVersion() >= 5);
    REQUIRE(persist::store::upsertAccount(db, {"saver", "Saver", "", "", 0, 0}));
    persist::CharacterRecord c;
    c.inventorySaved = true;
    c.bankTabs = 3;
    c.inventory = {{0, ItemStack{"coal", "", 5}}, {kBankBase + 80, ItemStack{"oak_log", "", 9}}};
    GearInstance g;
    g.uid = 77;
    g.gear = "sword";
    g.parts = {{"blade", "blade", "iron"}, {"hilt", "hilt", "oak"}};
    c.inventory.emplace_back(kBankBase + 1, g);
    const persist::store::SaveRow row{"saver", c, true};
    REQUIRE(persist::store::saveCharacters(db, std::span(&row, 1)));
    const auto back = persist::store::loadCharacter(db, "saver");
    REQUIRE(back);
    CHECK(back->bankTabs == 3);
    REQUIRE(back->inventory.size() == 3);
    CHECK(persist::store::maxGearUid(db) == 77); // banked gear still reserves its uid
}

TEST_CASE("bank over the network: a banker, deposits, withdrawals, tabs and walking away")
{
    Harness h(27292);
    auto& a = h.addBot("Saver", {-12.5f, 2.5f}); // the dev banker stands at (-12.5, 4.5)
    REQUIRE(h.pumpUntil(20.0, [&]
    { return a.connected() && a.character() && a.haveInventory() && h.server->vendors().size() == 3; }));
    net::NetId banker = 0, trader = 0;
    for (net::NetId v : h.server->vendors())
        if (const sim::Combatant* c = h.server->combatantOf(v))
        {
            if (std::abs(c->position.x + 12.5f) < 0.6f) banker = v;
            if (std::abs(c->position.x + 6.5f) < 0.6f) trader = v;
        }
    REQUIRE(banker);
    REQUIRE(trader);
    h.pumpUntil(1.0, []
    { return false; });

    // Nothing works before the bank is open; a trader is not a banker.
    CHECK_FALSE(h.act(a, net::ActionKind::BankDeposit, {slotOf(a.inventory(), "coal")}).ok);
    CHECK_FALSE(h.act(a, net::ActionKind::BankOpen, {static_cast<i32>(trader)}).ok);

    // Opening the banker as a vendor (what Talk does) opens the bank: two tabs, two to buy.
    REQUIRE(h.act(a, net::ActionKind::VendorOpen, {static_cast<i32>(banker)}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.bank().has_value(); }));
    CHECK(a.bank()->tabs == 2);
    CHECK(a.bank()->maxTabs == 4);
    CHECK(a.bank()->nextTabPrice == 500);
    CHECK(a.bank()->slots.empty());
    CHECK_FALSE(a.vendor().has_value());

    // Deposit the coal stack: out of the bag, into the bank.
    const u32 coal = a.inventory().count("coal");
    REQUIRE(coal > 0);
    REQUIRE(h.act(a, net::ActionKind::BankDeposit, {slotOf(a.inventory(), "coal")}).ok);
    CHECK(a.inventory().count("coal") == 0);
    CHECK(bankCount(*a.bank(), "coal") == coal);
    // Withdraw 5 into an empty bag slot; put 2 back into the bank stack.
    const int bankRef = a.bank()->slots.front().ref;
    const int empty = firstEmpty(a.inventory());
    REQUIRE(empty >= 0);
    REQUIRE(h.act(a, net::ActionKind::BankMove, {bankRef, empty, 5}).ok);
    CHECK(a.inventory().count("coal") == 5);
    CHECK(bankCount(*a.bank(), "coal") == coal - 5);
    REQUIRE(h.act(a, net::ActionKind::BankMove, {empty, bankRef, 2}).ok);
    CHECK(a.inventory().count("coal") == 3);
    CHECK(bankCount(*a.bank(), "coal") == coal - 3);
    // Within the bank, and refusals: an equipment ref, a slot past the tabs bought.
    REQUIRE(h.act(a, net::ActionKind::BankMove, {bankRef, kBankBase + 40, 0}).ok);
    CHECK(a.bank()->slots.front().ref == kBankBase + 40);
    CHECK_FALSE(h.act(a, net::ActionKind::BankMove, {kBankBase + 40, kEquipBase, 0}).ok);
    CHECK_FALSE(h.act(a, net::ActionKind::BankMove, {kBankBase + 40, kBankBase + 80, 0}).ok);
    const Bank* bank = h.server->bankOf(a.entityId());
    REQUIRE(bank);
    CHECK(bank->used() == 1);

    // Tabs cost gold: 500, then 2500, then there are no more.
    CHECK_FALSE(h.act(a, net::ActionKind::BankBuyTab).ok);
    h.server->debugGiveGold(a.entityId(), 3000);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.gold() >= 3000; }));
    const u64 gold = a.gold();
    REQUIRE(h.act(a, net::ActionKind::BankBuyTab).ok);
    CHECK(a.bank()->tabs == 3);
    CHECK(a.bank()->nextTabPrice == 2500);
    REQUIRE(h.act(a, net::ActionKind::BankBuyTab).ok);
    CHECK(a.bank()->tabs == 4);
    CHECK(a.bank()->nextTabPrice == 0);
    CHECK_FALSE(h.act(a, net::ActionKind::BankBuyTab).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.gold() == gold - 3000; }));
    CHECK(h.act(a, net::ActionKind::BankMove, {kBankBase + 40, kBankBase + 140, 0}).ok); // tab 4 is usable

    // Walking away closes the window.
    h.server->debugTeleport(a.entityId(), h.server->combatantOf(banker)->position + glm::vec3(0.0f, 0.0f, 16.0f));
    REQUIRE(h.pumpUntil(3.0, [&]
    { return !a.bank().has_value(); }));
    CHECK_FALSE(h.act(a, net::ActionKind::BankMove, {kBankBase + 140, kBankBase + 0, 0}).ok);
}

TEST_CASE("bank: what's in it and its tabs survive a server restart")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_bank";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    {
        Harness h(27293, dir);
        REQUIRE(h.server->persistent());
        auto* a = &h.addBot("Hoarder", {-12.5f, 2.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a->connected() && a->character() && a->haveInventory() && h.server->vendors().size() == 3; }));
        net::NetId banker = 0;
        for (net::NetId v : h.server->vendors())
            if (const sim::Combatant* c = h.server->combatantOf(v); c && std::abs(c->position.x + 12.5f) < 0.6f) banker = v;
        REQUIRE(banker);
        h.pumpUntil(1.0, []
        { return false; });
        REQUIRE(h.act(*a, net::ActionKind::BankOpen, {static_cast<i32>(banker)}).ok);
        const u32 coal = a->inventory().count("coal");
        REQUIRE(h.act(*a, net::ActionKind::BankDeposit, {slotOf(a->inventory(), "coal")}).ok);
        h.server->debugGiveGold(a->entityId(), 500);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return a->gold() >= 500; }));
        REQUIRE(h.act(*a, net::ActionKind::BankBuyTab).ok);
        REQUIRE(h.act(*a, net::ActionKind::BankMove, {a->bank()->slots.front().ref, kBankBase + 100, 0}).ok); // on tab 3
        a->stop();
        REQUIRE(h.pumpUntil(5.0, [&]
        { return h.server->playerCount() == 0; }));

        h.restart();
        a = &h.addBot("Hoarder", {-12.5f, 2.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a->connected() && a->haveInventory(); }));
        const Bank* bank = h.server->bankOf(a->entityId());
        REQUIRE(bank);
        CHECK(bank->tabs() == 3);
        CHECK(bank->used() == 1);
        const auto* st = std::get_if<ItemStack>(&bank->at(kBankBase + 100));
        REQUIRE(st);
        CHECK(st->item == "coal");
        CHECK(st->count == coal);
        CHECK(a->inventory().count("coal") == 0); // the starter kit doesn't come back
        a->stop();
        h.pumpUntil(0.5, []
        { return false; });
        h.server->shutdown();
    }
    std::filesystem::remove_all(dir, ec);
}
