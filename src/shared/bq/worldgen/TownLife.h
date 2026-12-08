#pragma once
// Where townsfolk walk (docs/TOWNS.md, "Townsfolk"). Built once from a laid-out town: a graph of
// points along its roads and across its squares, one point in the middle of every underground hall
// (joined to the halls it touches), the farms, and the spot farm workers go to at night (the inn,
// else the square nearest the centre). The server walks npc creatures along it; the Editor and
// the tests read it too. Heights are hints: the server snaps them to the nav grid's floors.
#include "bq/core/Types.h"

#include <glm/vec3.hpp>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace bq
{

struct TownPlan;

struct TownLife
{
    struct Node
    {
        glm::vec3 pos{0.0f};    // x, z at a cell centre; y = the floor it should be on (a hint)
        bool underground = false;
        std::vector<u32> links; // walkable neighbours
    };
    struct Farm
    {
        i32 minX = 0, minZ = 0, maxX = 0, maxZ = 0; // the part's footprint (inclusive)
        float y = 0.0f;                             // its ground
        u32 node = 0;                               // the graph point workers come and go by
        bool underground = false;
    };

    std::string name;           // the town's name
    std::vector<Node> nodes;
    std::vector<Farm> farms;
    u32 square = 0;             // the point nearest the centre
    u32 nightSpot = 0;          // where farm workers spend the night
    bool empty() const { return nodes.empty(); }

    // The node nearest a position (underground nodes only match within 6 m of their height).
    std::optional<u32> nearest(const glm::vec3& p) const;
    // Shortest route (node indices, `from` first, `to` last); empty when they are not joined.
    std::vector<u32> route(u32 from, u32 to) const;
    // Nodes joined to `from` (itself included), for checks.
    size_t reachableFrom(u32 from) const;
};

// `surface` gives the ground height at a column (the world generator's, with towns levelled).
TownLife buildTownLife(const TownPlan& plan, const std::function<float(i32, i32)>& surface);

} // namespace bq
