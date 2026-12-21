// Protocol v7 dungeon messages (Stage 5): round trips, malformed input rejected, and the client's
// realm gate (old-realm traffic still in flight on the other channel is dropped).
#include <doctest.h>

#include "bq/net/DungeonMessages.h"
#include "bq/net/GameMessages.h"
#include "bq/net/ItemMessages.h"
#include "bq/net/RealmGate.h"

using namespace bq;
using namespace bq::net;

TEST_CASE("v7 dungeon messages round-trip and reject garbage")
{
    CHECK(kProtocolVersion >= 7);
    RealmChange rc{9, 1234, RealmKind::Dungeon, "crypt", 0x1122334455667788ull, {1.5f, 2.0f, -3.5f}, "The Sunken Crypt"};
    auto p = encode(rc);
    auto back = decodeRealmChange(p);
    REQUIRE(back);
    CHECK(back->realm == 9);
    CHECK(back->tick == 1234);
    CHECK(back->kind == RealmKind::Dungeon);
    CHECK(back->dungeonId == "crypt");
    CHECK(back->seed == 0x1122334455667788ull);
    CHECK(back->spawn.z == doctest::Approx(-3.5f));
    CHECK(back->name == "The Sunken Crypt");
    CHECK(back->themeTags.empty());
    rc.themeTags = {"desert", "cave"};
    auto backThemed = decodeRealmChange(encode(rc));
    REQUIRE(backThemed);
    CHECK(backThemed->themeTags == std::vector<std::string>{"desert", "cave"});
    rc.themeTags.clear();
    // A dungeon needs an id; the overworld has none.
    rc.dungeonId.clear();
    CHECK_FALSE(decodeRealmChange(encode(rc)));
    rc.kind = RealmKind::Overworld;
    CHECK(decodeRealmChange(encode(rc)));
    p.pop_back();
    CHECK_FALSE(decodeRealmChange(p));

    PortalGroup pg{"crypt", "The Sunken Crypt", 7.5f, 2, 5};
    auto pgb = decodePortalGroup(encode(pg));
    REQUIRE(pgb);
    CHECK(pgb->members == 2);
    CHECK(pgb->countdown == doctest::Approx(7.5f));
    CHECK_FALSE(pgb->exiting());
    PortalGroup exitPg{"crypt", "The Sunken Crypt", 4.0f, 0, 0};
    auto exitBack = decodePortalGroup(encode(exitPg));
    REQUIRE(exitBack);
    CHECK(exitBack->exiting());
    pg.members = 9; // more than the maximum
    CHECK_FALSE(decodePortalGroup(encode(pg)));

    EncounterState es{42, 3, true, false, "The Bone Warden"};
    auto esb = decodeEncounterState(encode(es));
    REQUIRE(esb);
    CHECK(esb->boss == 42);
    CHECK(esb->phase == 3);
    CHECK(esb->sealed);
    CHECK_FALSE(esb->cleared);

    CreatureYell y{42, "Rise, my archers!"};
    auto yb = decodeCreatureYell(encode(y));
    REQUIRE(yb);
    CHECK(yb->text == y.text);
    y.text = std::string(400, 'a'); // truncated on encode
    CHECK(decodeCreatureYell(encode(y))->text.size() == kMaxYellLength);

    DebugPath dp{7, {{1, 2, 3}, {4, 5, 6}}};
    auto dpb = decodeDebugPath(encode(dp));
    REQUIRE(dpb);
    CHECK(dpb->points.size() == 2);
    CHECK(dpb->points[1].y == doctest::Approx(5.0f));

    // Types 50..54 are known; 55 isn't.
    for (u8 t = 50; t <= 54; ++t) CHECK(peekType(Packet{t}).has_value());
    CHECK_FALSE(peekType(Packet{55}).has_value());
    // New actions decode.
    PlayerAction a{1, ActionKind::LeaveInstance, {}, {}};
    CHECK(decodePlayerAction(encode(a)));
    a.kind = ActionKind::JoinInstance;
    a.strs = {"alpha"};
    CHECK(decodePlayerAction(encode(a)));
}

TEST_CASE("the realm gate drops old-realm traffic until both channels have switched")
{
    RealmGate gate;
    std::optional<RealmChange> change;
    const Packet rc = encode(RealmChange{3, 500, RealmKind::Dungeon, "crypt", 1, {}, "Crypt"});
    const Packet spawn = encode(EntitySpawn{});
    const Packet column = encode(ColumnInfo{});

    // Before any change everything passes.
    CHECK(gate.filter(Channel::Control, MessageType::EntitySpawn, spawn, change) == RealmGate::Verdict::Process);
    // The Control copy arrives first: the client switches; stream traffic is old until its copy.
    CHECK(gate.filter(Channel::Control, MessageType::RealmChange, rc, change) == RealmGate::Verdict::NewRealm);
    REQUIRE(change);
    CHECK(change->realm == 3);
    CHECK(gate.filter(Channel::Stream, MessageType::ColumnInfo, column, change) == RealmGate::Verdict::Drop);
    CHECK(gate.filter(Channel::Control, MessageType::EntitySpawn, spawn, change) == RealmGate::Verdict::Process);
    CHECK(gate.filter(Channel::Control, MessageType::InventoryState, spawn, change) == RealmGate::Verdict::Process);
    CHECK(gate.filter(Channel::Stream, MessageType::RealmChange, rc, change) == RealmGate::Verdict::Duplicate);
    CHECK(gate.filter(Channel::Stream, MessageType::ColumnInfo, column, change) == RealmGate::Verdict::Process);
    // Snapshots from before the change are stale.
    CHECK(gate.staleSnapshot(499));
    CHECK_FALSE(gate.staleSnapshot(500));

    // Back out, Stream copy first this time: Control entity traffic is old until its copy.
    const Packet back = encode(RealmChange{0, 900, RealmKind::Overworld, "", 1, {}, ""});
    CHECK(gate.filter(Channel::Stream, MessageType::RealmChange, back, change) == RealmGate::Verdict::NewRealm);
    CHECK(gate.filter(Channel::Control, MessageType::EntitySpawn, spawn, change) == RealmGate::Verdict::Drop);
    CHECK(gate.filter(Channel::Control, MessageType::ActionResult, spawn, change) == RealmGate::Verdict::Process);
    CHECK(gate.filter(Channel::Control, MessageType::RealmChange, back, change) == RealmGate::Verdict::Duplicate);
    CHECK(gate.filter(Channel::Control, MessageType::EntitySpawn, spawn, change) == RealmGate::Verdict::Process);
}
