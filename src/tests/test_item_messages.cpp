#include <doctest.h>

#include "bq/net/ItemMessages.h"

using namespace bq;
using namespace bq::net;

TEST_CASE("item messages: round trips")
{
    SUBCASE("PlayerAction")
    {
        PlayerAction a{42, ActionKind::Assemble, {3, -1, 7}, {"sword"}};
        auto d = decodePlayerAction(encode(a));
        REQUIRE(d);
        CHECK(d->requestId == 42);
        CHECK(d->kind == ActionKind::Assemble);
        CHECK(d->ints == std::vector<i32>{3, -1, 7});
        CHECK(d->strs == std::vector<std::string>{"sword"});
        CHECK(d->intAt(5, -9) == -9);
    }
    SUBCASE("ActionResult")
    {
        auto d = decodeActionResult(encode(ActionResult{7, false, "needs a forge"}));
        REQUIRE(d);
        CHECK_FALSE(d->ok);
        CHECK(d->message == "needs a forge");
    }
    SUBCASE("Inventory state and delta")
    {
        GearInstance g;
        g.uid = 99;
        g.gear = "sword";
        g.parts = {{"blade", "blade", "steel"}, {"hilt", "hilt", "oak"}};
        g.affixes = {"glowing"};
        g.upgrade = 3;
        InventoryUpdate u;
        u.full = true;
        u.slots = {{0, ItemStack{"iron_ore", {}, 12}}, {5, ItemStack{"blade", "iron", 2}}, {kEquipBase, g}, {7, std::monostate{}}};
        const auto pk = encode(u);
        CHECK(peekType(pk) == MessageType::InventoryState);
        auto d = decodeInventoryUpdate(pk);
        REQUIRE(d);
        CHECK(d->full);
        REQUIRE(d->slots.size() == 4);
        CHECK(std::get<ItemStack>(d->slots[1].content) == ItemStack{"blade", "iron", 2});
        CHECK(std::get<GearInstance>(d->slots[2].content) == g);
        CHECK(std::holds_alternative<std::monostate>(d->slots[3].content));
        u.full = false;
        CHECK(peekType(encode(u)) == MessageType::InventoryDelta);
        CHECK_FALSE(decodeInventoryUpdate(encode(u))->full);
    }
    SUBCASE("PlayerStats, GatherProgress, BlockUpdate, ServerMessage")
    {
        PlayerStats ps;
        ps.stats = {{"move_speed", 1.25f}, {"damage", 9.5f}};
        CHECK(decodePlayerStats(encode(ps))->stats == ps.stats);
        auto g = decodeGatherProgress(encode(GatherProgress{1, -2, 3, 0.5f, 2.0f, GatherState::Done, "+2 Iron Ore"}));
        REQUIRE(g);
        CHECK(g->y == -2);
        CHECK(g->state == GatherState::Done);
        CHECK(g->message == "+2 Iron Ore");
        auto b = decodeBlockUpdate(encode(BlockUpdate{-5, 70, 12, 0xABCD1234u}));
        REQUIRE(b);
        CHECK(b->voxel == 0xABCD1234u);
        CHECK(decodeServerMessage(encode(ServerMessage{"hello"}))->text == "hello");
    }
    SUBCASE("EntityAppearance from an inventory")
    {
        Inventory inv;
        GearInstance g;
        g.gear = "helm";
        g.parts = {{"shell", "helm_shell", "iron"}};
        g.upgrade = 1;
        inv.set(kEquipBase + 2, g);
        auto a = appearanceOf(5, inv, 0x9FD3FFFFu, 6.0f);
        model::CharacterLook cl;
        cl.bodyType = model::hashAppearanceId("female");
        cl.primaryColor = 0x88C08EFFu;
        cl.secondaryColor = 0x6E432AFFu;
        cl.hair = model::hashAppearanceId("side_braid");
        cl.top = model::hashAppearanceId("tunic_scoop");
        cl.hands = model::hashAppearanceId("wraps_and_gloves");
        cl.waist = model::hashAppearanceId("belt_sash");
        cl.legs = model::hashAppearanceId("trousers_adventurer");
        cl.feet = model::hashAppearanceId("boots_cuffed_grey");
        a.look = cl;
        REQUIRE(a.slots.size() == 1);
        CHECK(a.slots[0].slot == 2);
        CHECK(a.slots[0].gear == ItemDatabase::hashId("helm"));
        CHECK(a.slots[0].parts[0].material == ItemDatabase::hashId("iron"));
        auto d = decodeEntityAppearance(encode(a));
        REQUIRE(d);
        CHECK(*d == a);
        CHECK(appearanceOf(5, inv, 0, 6.0f).lightRadius == 0.0f); // no glow, no light
    }
}

TEST_CASE("item messages: malformed packets are rejected")
{
    auto pk = encode(PlayerAction{1, ActionKind::Move, {1, 2}, {}});
    pk[5] = 250; // unknown action kind
    CHECK_FALSE(decodePlayerAction(pk));
    auto inv = encode(InventoryUpdate{false, {{3, ItemStack{"coal", {}, 4}}}});
    inv.push_back(0); // trailing garbage
    CHECK_FALSE(decodeInventoryUpdate(inv));
    auto bad = encode(InventoryUpdate{false, {{3, ItemStack{"coal", {}, 4}}}});
    bad[2] = 60; // slot ref outside bag and equipment
    CHECK_FALSE(decodeInventoryUpdate(bad));
    CHECK_FALSE(decodeEntityAppearance(encode(EntityAppearance{0, 0, 0, {}}))); // id 0
    Packet truncated = encode(BlockUpdate{1, 2, 3, 4});
    truncated.resize(6);
    CHECK_FALSE(decodeBlockUpdate(truncated));
    CHECK(peekType(Packet{29}) == MessageType::ActionBarState); // v5
    CHECK(peekType(Packet{30}) == std::nullopt);
    CHECK(peekType(Packet{90}) == MessageType::LootState); // v22

    LootState ls;
    ls.source = LootSource::Creature;
    ls.entity = 42;
    ls.title = "Wolf";
    ls.gold = 15;
    ls.items.push_back({1, ItemStack{"wolf_pelt", {}, 2}});
    auto d = decodeLootState(encode(ls));
    REQUIRE(d);
    CHECK(d->source == LootSource::Creature);
    CHECK(d->entity == 42);
    CHECK(d->title == "Wolf");
    CHECK(d->gold == 15);
    REQUIRE(d->items.size() == 1);
    CHECK(d->items[0].id == 1);
    CHECK(std::get<ItemStack>(d->items[0].content).item == "wolf_pelt");
    CHECK(std::get<ItemStack>(d->items[0].content).count == 2);
}
