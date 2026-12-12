#pragma once
// Faction messages (Stage 11, protocol v18; docs/FACTIONS.md, docs/NETWORK_PROTOCOL.md). Both
// sides load the same factions.json (the content hash matches), so the message carries ids and
// standings; the client works out tiers itself.
#include "bq/net/Protocol.h"

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace bq::net
{

inline constexpr size_t kMaxReputation = 256;

// Server -> owner: `full` at join (every faction with a standing other than 0; the rest are 0),
// then the standings that changed.
struct RepState
{
    bool full = false;
    struct Entry
    {
        std::string faction; // <= 64
        i32 standing = 0;
    };
    std::vector<Entry> standings;
};

Packet encode(const RepState& m);
std::optional<RepState> decodeRepState(std::span<const u8> p);

} // namespace bq::net
