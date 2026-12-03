#include <doctest.h>

#include "bq/core/Sha256.h"
#include "bq/persist/CharacterStore.h"
#include "bq/persist/IoThread.h"

#include <filesystem>
#include <fstream>

using namespace bq;
using namespace bq::persist;

namespace
{

std::filesystem::path freshDir(const char* name)
{
    const auto dir = std::filesystem::temp_directory_path() / name;
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}

GearInstance sword(u64 uid)
{
    GearInstance g;
    g.uid = uid;
    g.gear = "sword";
    g.parts = {{"blade", "blade", "iron"}, {"hilt", "hilt", "oak"}};
    g.affixes = {"keen"};
    g.upgrade = 2;
    return g;
}

} // namespace

TEST_CASE("SHA-256 matches the FIPS test vectors")
{
    auto hex = [](std::string_view s)
    { return toHex(sha256({reinterpret_cast<const u8*>(s.data()), s.size()})); };
    CHECK(hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
        "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    std::string million(1000000, 'a');
    CHECK(hex(million) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    std::array<u8, 32> a{}, b{};
    CHECK(secureRandomBytes(a));
    CHECK(secureRandomBytes(b));
    CHECK(a != b);
}

TEST_CASE("Database: schema, accounts, characters with inventory and gear round-trip")
{
    Database db;
    REQUIRE(db.open(":memory:"));
    REQUIRE(store::migrate(db));
    CHECK(db.userVersion() == kGameSchemaVersion);
    CHECK(store::migrate(db)); // idempotent

    const std::array<u8, 4> key{1, 2, 3, 4};
    AccountRecord acc{"alice", "Alice", hashAccountKey("00ff", key), "00ff", 100, 0};
    REQUIRE(store::upsertAccount(db, acc));
    CHECK(foldName("ALiCe") == "alice");

    CharacterRecord c;
    c.cls = "fighter";
    c.spec = "berserker";
    c.level = 12;
    c.xp = 345;
    c.gold = 9876543210ull;
    c.hasPosition = true;
    c.x = 10.5f, c.y = 42.0f, c.z = -7.25f, c.yaw = 1.5f;
    c.actionBar = R"({"slots":[]})";
    c.inventorySaved = true;
    c.inventory.emplace_back(0, ItemStack{"oak_log", "", 17});
    c.inventory.emplace_back(3, ItemStack{"blade", "iron", 1});
    c.inventory.emplace_back(kEquipBase, sword(41));
    std::vector<store::SaveRow> rows{{"alice", c, true}};
    REQUIRE(store::saveCharacters(db, rows));

    auto back = store::loadCharacter(db, "alice");
    REQUIRE(back);
    CHECK(back->cls == "fighter");
    CHECK(back->spec == "berserker");
    CHECK(back->level == 12);
    CHECK(back->xp == 345);
    CHECK(back->gold == 9876543210ull);
    CHECK(back->hasPosition);
    CHECK(back->x == doctest::Approx(10.5f));
    CHECK(back->z == doctest::Approx(-7.25f));
    CHECK(back->actionBar == c.actionBar);
    REQUIRE(back->inventory.size() == 3);
    CHECK(std::get<ItemStack>(back->inventory[0].second) == ItemStack{"oak_log", "", 17});
    CHECK(std::get<ItemStack>(back->inventory[1].second) == ItemStack{"blade", "iron", 1});
    CHECK(back->inventory[2].first == kEquipBase);
    CHECK(std::get<GearInstance>(back->inventory[2].second) == sword(41));
    CHECK(store::maxGearUid(db) == 41);
    CHECK_FALSE(store::loadCharacter(db, "nobody"));

    // Saving again without the inventory keeps the rows; with it, replaces them.
    c.level = 13;
    c.inventory.pop_back();
    rows = {{"alice", c, false}};
    REQUIRE(store::saveCharacters(db, rows));
    back = store::loadCharacter(db, "alice");
    CHECK(back->level == 13);
    CHECK(back->inventory.size() == 3);
    rows = {{"alice", c, true}};
    REQUIRE(store::saveCharacters(db, rows));
    CHECK(store::loadCharacter(db, "alice")->inventory.size() == 2);

    // A character for an account that doesn't exist is refused, and nothing in the batch is kept.
    CharacterRecord ghost;
    ghost.level = 99;
    c.level = 50;
    rows = {{"alice", c, true}, {"ghost", ghost, true}};
    CHECK_FALSE(store::saveCharacters(db, rows));
    CHECK(store::loadCharacter(db, "alice")->level == 13);
    CHECK_FALSE(store::loadCharacter(db, "ghost"));

    // Accounts and meta.
    const auto accounts = store::loadAccounts(db);
    REQUIRE(accounts.size() == 1);
    CHECK(accounts[0].display == "Alice");
    CHECK(accounts[0].keyHash == hashAccountKey("00ff", key));
    CHECK(store::setMeta(db, "next_gear_uid", "77"));
    CHECK(store::meta(db, "next_gear_uid") == "77");

    // World timers and props.
    std::vector<SavedTimer> timers{{1, 2, 3, 10, 20, 4.5}};
    std::vector<SavedProp> props{{4, 5, 6, "Alice", "workbench", 0}};
    REQUIRE(store::saveWorldState(db, timers, props));
    std::vector<SavedTimer> t2;
    std::vector<SavedProp> p2;
    store::loadWorldState(db, t2, p2);
    REQUIRE(t2.size() == 1);
    CHECK(t2[0].to == 20);
    CHECK(t2[0].remaining == doctest::Approx(4.5));
    REQUIRE(p2.size() == 1);
    CHECK(p2[0].owner == "Alice");
    CHECK(p2[0].item == "workbench");
}

TEST_CASE("Database: newer schemas, corrupt files and Stage 4 imports")
{
    const auto dir = freshDir("bq_test_db");
    {
        Database db;
        REQUIRE(db.open(dir / "future.db"));
        REQUIRE(db.setUserVersion(kGameSchemaVersion + 1));
        CHECK_FALSE(store::migrate(db)); // written by a newer server: don't touch it
    }
    {
        std::ofstream f(dir / "garbage.db", std::ios::binary);
        f << std::string(4096, 'x');
    }
    Database bad;
    CHECK_FALSE(bad.open(dir / "garbage.db"));

    // Stage 4 character files become unclaimed accounts.
    const auto chars = dir / "characters";
    std::filesystem::create_directories(chars);
    std::ofstream(chars / "Oldtimer.json") << R"({"version":1,"class":"mage","spec":"","level":7,"xp":12,"action_bar":{"slots":[]}})";
    std::ofstream(chars / "broken.json") << "{nope";
    Database db;
    REQUIRE(db.open(dir / "game.db"));
    REQUIRE(store::migrate(db));
    CHECK(store::importJsonCharacters(db, chars) == 1);
    CHECK(store::importJsonCharacters(db, chars) == 0); // already there
    const auto accounts = store::loadAccounts(db);
    REQUIRE(accounts.size() == 1);
    CHECK(accounts[0].key == "oldtimer");
    CHECK(accounts[0].keyHash.empty());
    auto c = store::loadCharacter(db, "oldtimer");
    REQUIRE(c);
    CHECK(c->cls == "mage");
    CHECK(c->level == 7);
    CHECK_FALSE(c->inventorySaved);
}

TEST_CASE("IoThread runs jobs in order and flushes on demand")
{
    const auto dir = freshDir("bq_test_io");
    std::vector<int> order;
    {
        IoThread io(dir / "io.db", [](Database& db)
        {
            store::migrate(db);
        });
        REQUIRE(io.ok());
        for (int i = 0; i < 50; ++i) io.post([&order, i](Database&)
        {
            order.push_back(i);
        });
        io.flush();
        CHECK(order.size() == 50);
        io.post([&order](Database&)
        {
            order.push_back(50);
        });
    } // the destructor runs what's left
    REQUIRE(order.size() == 51);
    for (int i = 0; i < 51; ++i) CHECK(order[static_cast<size_t>(i)] == i);
    IoThread bad(dir / "missing_dir_is_created" / "x.db");
    CHECK(bad.ok());
}
