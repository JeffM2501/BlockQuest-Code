#include <doctest.h>

#include "bq/sim/Replication.h"

#include <cmath>
#include <unordered_map>
#include <unordered_set>

using namespace bq;
using namespace bq::sim;

namespace
{

struct Scene
{
    std::unordered_map<net::NetId, ReplicatedEntity> entities;
    SpatialGrid grid;
    void rebuild()
    {
        grid.clear();
        for (const auto& [id, e] : entities) grid.insert(id, e.position);
    }
    void add(net::NetId id, glm::vec3 p)
    {
        ReplicatedEntity e;
        e.id = id;
        e.position = p;
        e.name = "e" + std::to_string(id);
        entities[id] = e;
    }
};

net::Snapshot selfAt(glm::vec3 p, u32 tick)
{
    net::Snapshot s;
    s.serverTick = tick;
    s.selfPosition = p;
    return s;
}

// Apply reliable messages to a client-side "known" set.
void applyReliable(const ReplicationOutput& out, std::unordered_set<net::NetId>& known)
{
    for (const auto& p : out.reliable)
    {
        if (auto s = net::decodeEntitySpawn(p)) known.insert(s->id);
        else if (auto d = net::decodeEntityDespawn(p)) known.erase(d->id);
    }
}

} // namespace

TEST_CASE("AOI spawns nearby entities only, with hysteresis at the edge")
{
    Scene scene;
    scene.add(1, {0, 0, 0});     // the client itself
    scene.add(2, {50, 0, 0});    // inside
    scene.add(3, {130, 0, 0});   // just outside 128
    scene.add(4, {800, 0, 0});   // far
    scene.rebuild();
    ReplicationConfig cfg;
    ClientView view(1, 1);
    std::unordered_set<net::NetId> known;
    auto out = view.update(scene.entities, scene.grid, selfAt({0, 0, 0}, 0), 0.0, cfg);
    applyReliable(out, known);
    CHECK(known == std::unordered_set<net::NetId>{2});

    // 2 walks to 140 m: still inside the hysteresis band (128 + 16), stays known.
    scene.entities[2].position = {140, 0, 0};
    scene.rebuild();
    applyReliable(view.update(scene.entities, scene.grid, selfAt({0, 0, 0}, 1), 0.05, cfg), known);
    CHECK(known.contains(2));
    // ...and at 150 m it is despawned. 3 walks in to 100 m and is spawned.
    scene.entities[2].position = {150, 0, 0};
    scene.entities[3].position = {100, 0, 0};
    scene.rebuild();
    applyReliable(view.update(scene.entities, scene.grid, selfAt({0, 0, 0}, 2), 0.1, cfg), known);
    CHECK_FALSE(known.contains(2));
    CHECK(known.contains(3));
    CHECK_FALSE(known.contains(4));

    // Removed entities are despawned via forget().
    scene.entities.erase(3);
    scene.rebuild();
    view.forget(3);
    applyReliable(view.update(scene.entities, scene.grid, selfAt({0, 0, 0}, 3), 0.15, cfg), known);
    CHECK(known.empty());
}

TEST_CASE("Snapshots respect the byte budget and still refresh every entity within a second")
{
    // 127 others crowded within 20 m, all moving every tick: the worst case for one client.
    Scene scene;
    scene.add(1, {0, 0, 0});
    for (net::NetId id = 2; id <= 128; ++id)
    {
        const float a = static_cast<float>(id) * 0.7f;
        scene.add(id, {std::cos(a) * (2.0f + static_cast<float>(id % 18)), 0.0f, std::sin(a) * (2.0f + static_cast<float>(id % 18))});
    }
    ReplicationConfig cfg;
    cfg.budgetBytes = 600; // tighter than default so the budget really binds
    ClientView view(1, 1);
    std::unordered_map<net::NetId, double> lastUpdate;
    double worstGap = 0.0;
    std::unordered_set<net::NetId> known;
    for (u32 tick = 0; tick < 100; ++tick)
    {
        const double now = tick * 0.05;
        for (auto& [id, e] : scene.entities)
            if (id != 1) e.position.x += 0.2f; // everyone moves
        scene.rebuild();
        auto out = view.update(scene.entities, scene.grid, selfAt({0, 0, 0}, tick), now, cfg);
        applyReliable(out, known);
        CHECK(out.snapshot.size() <= net::kSnapshotHeaderBytes + cfg.budgetBytes);
        auto snap = net::decodeSnapshot(out.snapshot);
        REQUIRE(snap);
        for (const auto& u : snap->entities)
        {
            CHECK(known.contains(u.id));
            if (lastUpdate.contains(u.id)) worstGap = std::max(worstGap, now - lastUpdate[u.id]);
            lastUpdate[u.id] = now;
        }
    }
    CHECK(known.size() == 127);
    CHECK(lastUpdate.size() == 127);
    MESSAGE("worst gap between updates of one entity: ", worstGap, " s");
    CHECK(worstGap <= 1.0 + 1e-6);
}

TEST_CASE("Unchanged entities are not resent every tick")
{
    Scene scene;
    scene.add(1, {0, 0, 0});
    scene.add(2, {10, 0, 0});
    scene.rebuild();
    ReplicationConfig cfg;
    ClientView view(1, 1);
    size_t updates = 0;
    for (u32 tick = 0; tick < 40; ++tick)
    { // 2 s standing still
        auto out = view.update(scene.entities, scene.grid, selfAt({0, 0, 0}, tick), tick * 0.05, cfg);
        updates += net::decodeSnapshot(out.snapshot)->entities.size();
    }
    CHECK(updates <= 2); // only the 1 Hz refreshes
}
