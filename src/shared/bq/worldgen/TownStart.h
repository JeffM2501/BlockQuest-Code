#pragma once
// Where new characters start (Stage 17 milestone 5, docs/TOWNS.md#where-new-characters-start): the inn
// of the walled town nearest the world's origin. It comes from the seed alone, like the towns.
#include "bq/core/Types.h"

#include <glm/vec3.hpp>

#include <optional>
#include <string>
#include <vector>

namespace bq
{

class WorldGenerator;
struct PlacedStamp;
struct TownPlan;

struct TownStart
{
    std::string town, type;       // "Ashford", "walled_town"
    glm::vec3 keeper{0.0f};       // where the innkeeper stands
    std::vector<glm::vec3> spots; // on the inn's floor, under its roof, clear of the furniture; nearest the innkeeper first
};

// The clear floor inside a building around one of its npc anchors (`tag`): cells one can walk to from
// it, with a roof over them, nothing in the 8 cells around, and at least 2 m from it.
std::vector<glm::vec3> indoorSpots(const PlacedStamp& building, const std::string& tag, glm::vec3* anchor = nullptr);

// The start in this town, if it has an inn with room in it.
std::optional<TownStart> startInTown(const TownPlan& plan);

// The nearest walled town (its type asks for the "wall" district) with such an inn whose centre is
// within `reach` metres of the origin.
std::optional<TownStart> findTownStart(const WorldGenerator& gen, float reach);

} // namespace bq
