#include <doctest.h>

#include "bq/net/GameMessages.h"
#include "bq/schema/Chunk.h"

#include <cmath>

using namespace bq;
using namespace bq::net;

TEST_CASE("Handshake messages carry the Stage 2 fields")
{
    ClientHello h;
    h.playerName = "bot7";
    h.contentHash = 0xABCDEFull;
    h.streamRadius = 6;
    h.hasDebugSpawn = true;
    h.debugSpawnX = -120.5f;
    h.debugSpawnZ = 77.25f;
    auto hb = decodeClientHello(encode(h));
    REQUIRE(hb);
    CHECK(hb->streamRadius == 6);
    CHECK(hb->hasDebugSpawn);
    CHECK(hb->debugSpawnX == -120.5f);
    CHECK(peekHelloVersion(encode(h)) == kProtocolVersion);

    ServerWelcome w;
    w.clientId = 3;
    w.entityId = 42;
    w.spawnX = 1.5f;
    w.spawnY = 30.0f;
    w.spawnZ = -2.5f;
    w.spawnYaw = 1.25f;
    w.aoiRadius = 128.0f;
    w.streamRadius = 10;
    w.allowFly = true;
    w.serverName = "s";
    auto wb = decodeServerWelcome(encode(w));
    REQUIRE(wb);
    CHECK(wb->entityId == 42);
    CHECK(wb->spawnY == 30.0f);
    CHECK(wb->spawnYaw == 1.25f);
    CHECK(wb->streamRadius == 10);
    CHECK(wb->allowFly);
}

TEST_CASE("Input batches round-trip and reject oversize or truncated packets")
{
    InputBatch b;
    b.firstSeq = 1000;
    for (int i = 0; i < 6; ++i) b.cmds.push_back({static_cast<i8>(i * 20 - 60), 127, static_cast<u16>(i * 1000), static_cast<u8>(i)});
    const auto p = encode(b);
    CHECK(p.size() == 1 + 4 + 1 + 4 + 5 * 2 + 6 * 3); // the first yaw is 0, as in an empty command
    auto back = decodeInputBatch(p);
    REQUIRE(back);
    CHECK(back->firstSeq == 1000);
    CHECK(back->cmds == b.cmds);

    auto cut = p;
    cut.pop_back();
    CHECK_FALSE(decodeInputBatch(cut));
    auto lie = p;
    lie[5] = 200; // claims 200 commands
    CHECK_FALSE(decodeInputBatch(lie));
    CHECK_FALSE(decodeInputBatch(Packet{}));
    CHECK_FALSE(decodeSnapshot(p)); // wrong type

    // v38: a command like the one before it costs two bits, so walking straight on is small.
    InputBatch same;
    same.firstSeq = 7;
    same.cmds.assign(kInputsRepeated, {0, 127, 5000, 2});
    const auto small = encode(same);
    CHECK(small.size() == 1 + 4 + 1 + 4 + 5);
    REQUIRE(decodeInputBatch(small));
    CHECK(decodeInputBatch(small)->cmds == same.cmds);
    auto extra = small;
    extra[7] |= 0x80; // says a 16th command turned
    CHECK_FALSE(decodeInputBatch(extra));
}

TEST_CASE("Yaw quantisation wraps and stays within one step")
{
    for (float a = -20.0f; a < 20.0f; a += 0.37f)
    {
        const float back = dequantizeYaw16(quantizeYaw16(a));
        const float diff = std::remainder(back - a, 6.28318530718f);
        CHECK(std::abs(diff) < 0.0002f);
    }
}

TEST_CASE("Snapshots round-trip with 1/32 m precision and exact self state")
{
    Snapshot s;
    s.serverTick = 12345;
    s.lastInputSeq = 999;
    s.selfPosition = {1234.567f, 40.125f, -98765.4321f};
    s.selfVelocity = {1.0f, -2.5f, 0.0f};
    s.selfFlags = kEntityOnGround;
    s.self.breath = 77;
    s.self.maxBreath = 12;
    for (int i = 0; i < 50; ++i)
    {
        EntityUpdate e;
        e.id = static_cast<NetId>(i + 1);
        e.position = {-200000.0f + static_cast<float>(i) * 1000.37f, -60.0f + static_cast<float>(i) * 4.9f, 250000.0f - static_cast<float>(i) * 13.1f};
        e.yaw = static_cast<float>(i) * 0.3f;
        e.flags = static_cast<u8>(i & 7);
        s.entities.push_back(e);
    }
    const auto p = encode(s);
    CHECK(p.size() == kSnapshotHeaderBytes + 50 * kEntityUpdateBytes);
    auto back = decodeSnapshot(p);
    REQUIRE(back);
    CHECK(back->serverTick == 12345);
    CHECK(back->lastInputSeq == 999);
    CHECK(back->selfPosition == s.selfPosition); // exact
    CHECK(back->self == s.self);                 // breath included (v10)
    CHECK(kProtocolVersion >= 10);
    REQUIRE(back->entities.size() == 50);
    for (size_t i = 0; i < 50; ++i)
    {
        const auto& a = s.entities[i];
        const auto& b = back->entities[i];
        CHECK(b.id == a.id);
        CHECK(std::abs(b.position.x - a.position.x) <= 1.0f / 64.0f + 1e-3f);
        CHECK(std::abs(b.position.y - a.position.y) <= 1.0f / 64.0f + 1e-3f);
        CHECK(std::abs(b.position.z - a.position.z) <= 1.0f / 64.0f + 1e-3f);
        CHECK(std::abs(std::remainder(b.yaw - a.yaw, 6.28318530718f)) < 0.0125f);
        CHECK(b.flags == a.flags);
    }

    // Incremental building (the budgeted builder path) gives the same bytes.
    Snapshot head = s;
    head.entities.clear();
    auto inc = encode(head);
    for (const auto& e : s.entities) appendEntityUpdate(inc, e);
    CHECK(inc == p);

    auto cut = p;
    cut.resize(cut.size() - 3);
    CHECK_FALSE(decodeSnapshot(cut));
}

TEST_CASE("Entity lifecycle and streaming messages round-trip")
{
    EntitySpawn sp{17, EntityKind::Player, "alice", 0x3366CCFF, {1, 2, 3}, 1.0f};
    auto spb = decodeEntitySpawn(encode(sp));
    REQUIRE(spb);
    CHECK(spb->name == "alice");
    CHECK(spb->color == 0x3366CCFFu);
    CHECK_FALSE(decodeEntitySpawn(encode(EntitySpawn{0, EntityKind::Player, "x"})));

    CHECK(decodeEntityDespawn(encode(EntityDespawn{17}))->id == 17);

    ColumnInfo gen{-5, 9, 0, false, {}};
    auto genb = decodeColumnInfo(encode(gen));
    REQUIRE(genb);
    CHECK_FALSE(genb->hasHashes);
    CHECK(encode(gen).size() == 14);
    ColumnInfo hashed{3, -4, 2, true, {}};
    for (size_t i = 0; i < hashed.hashes.size(); ++i) hashed.hashes[i] = 0x1111111111111111ull * (i + 1);
    auto hb = decodeColumnInfo(encode(hashed));
    REQUIRE(hb);
    CHECK(hb->hashes == hashed.hashes);
    CHECK(hb->version == 2);

    Chunk c({2, 1, -3});
    c.set(4, 5, 6, Voxel::make(3));
    auto cd = decodeChunkData(encode(ChunkData{c.serialize()}));
    REQUIRE(cd);
    auto back = Chunk::deserialize(cd->blob);
    REQUIRE(back);
    CHECK(back->coord() == ChunkCoord{2, 1, -3});
    CHECK(back->get(4, 5, 6) == Voxel::make(3));

    ColumnUnload u{{{1, 2}, {-3, 4}}};
    CHECK(decodeColumnUnload(encode(u))->columns == u.columns);
    auto rq = decodeChunkRequest(encode(ChunkRequest{1, -2, 3}));
    REQUIRE(rq);
    CHECK(rq->cy == -2);
    auto corr = decodeServerCorrection(encode(ServerCorrection{{5, 6, 7}, 88}));
    REQUIRE(corr);
    CHECK(corr->inputSeq == 88);
}

TEST_CASE("Chunk content hash is stable and sensitive to edits")
{
    Chunk a({0, 0, 0});
    a.set(1, 1, 1, Voxel::make(2));
    Chunk b = Chunk::fromVoxels({0, 0, 0}, a.toVector());
    CHECK(a.contentHash() == b.contentHash());
    b.set(1, 1, 2, Voxel::make(2));
    CHECK(a.contentHash() != b.contentHash());
    CHECK(Chunk({0, 0, 0}).contentHash() == Chunk({5, 5, 5}).contentHash()); // content only, not position
}

TEST_CASE("Entity positions past what a snapshot can hold stop at the limit, not on the other side")
{
    Snapshot s;
    s.entities.push_back({1, {300000.0f, 5000.0f, -300000.0f}, 0.0f, 0, 255, 0});
    const auto back = decodeSnapshot(encode(s));
    REQUIRE(back);
    REQUIRE(back->entities.size() == 1);
    CHECK(back->entities[0].position.x == doctest::Approx(262144.0f));
    CHECK(back->entities[0].position.y == doctest::Approx(1023.96875f));
    CHECK(back->entities[0].position.z == doctest::Approx(-262144.0f));
}

TEST_CASE("Input goes out every third command, and at once when a key changes")
{
    const InputCommand still{}, walk{0, 127, 100, 0};
    CHECK_FALSE(inputDue(1, still, still));
    CHECK_FALSE(inputDue(2, walk, walk));
    CHECK(inputDue(kInputsPerSend, walk, walk));
    CHECK(inputDue(1, still, walk));
    CHECK(inputDue(1, walk, still));
    CHECK(inputDue(1, walk, {0, -127, 100, 0}));
    CHECK(inputDue(1, walk, {0, 127, 100, kButtonDodge}));
    CHECK_FALSE(inputDue(1, walk, {0, 100, 900, 0})); // turning, or a stick moving a little, can wait
}
