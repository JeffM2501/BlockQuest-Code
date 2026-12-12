#pragma once
// World map messages (Stage 10, protocol v17; docs/NETWORK_PROTOCOL.md, docs/WORLD_MAP_AND_TRAVEL.md).
#include "bq/net/GameMessages.h"
#include "bq/net/Protocol.h"
#include "bq/world/Exploration.h"

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace bq::net
{

inline constexpr size_t kMaxMapCellsPerMessage = 8192; // a full map goes out in several messages

// Server -> owner. `full`: forget what you had, this (and the messages after it without `full`)
// is everything; otherwise the cells and towns are new ones to add. The bind point travels with
// every message.
struct MapState
{
    bool full = false;
    std::vector<MapCell> cells;
    std::vector<TownKey> towns;
    bool hasBind = false;
    f32 bindX = 0.0f, bindZ = 0.0f;
    std::string bindName; // <= 64
};

// Server -> owner: the Caravan Master's travel window (docs/WORLD_MAP_AND_TRAVEL.md#caravans).
// master 0 closes it. Destinations are the towns this character has visited, nearest first, each
// with its fee for the trip from this master's town.
inline constexpr size_t kMaxCaravanDestinations = 512;
struct CaravanState
{
    NetId master = 0;
    std::string from; // this town's name (<= 64)
    struct Destination
    {
        TownKey town;
        std::string name; // <= 64
        u32 fee = 0;      // gold
        u32 metres = 0;   // straight line, centre to centre
    };
    std::vector<Destination> destinations;
};

// A client's copy of the map: what MapState messages have told it so far.
struct MapView
{
    bool have = false;   // a full MapState arrived
    Exploration explored;
    bool hasBind = false;
    f32 bindX = 0.0f, bindZ = 0.0f;
    std::string bindName;
    void apply(const MapState& m);
};

Packet encode(const MapState& m);
std::optional<MapState> decodeMapState(std::span<const u8> p);
Packet encode(const CaravanState& m);
std::optional<CaravanState> decodeCaravanState(std::span<const u8> p);

} // namespace bq::net
