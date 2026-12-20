#pragma once
// Helpers for tests that run a real GameServer on the shipped assets.
#include "bq/sim/GameServer.h"
#include "bq/sim/ServerWorld.h"
#include "bq/world/BlockRegistry.h"

#include <doctest.h>

#include <optional>
#include <string_view>

namespace test
{

// Clears the trees (log and leaves blocks) in the overworld columns from (minX, minZ) to (maxX, maxZ),
// so a test that fights near spawn doesn't depend on where the biomes put their trees (Stage 15: the
// art agent's denser plains trees grew one between the combat tests' players). The columns must be
// loaded: nullopt (and nothing cleared) while any isn't yet, so pump until it has a value. Returns
// how many blocks it cleared.
inline std::optional<int> clearTrees(bq::sim::GameServer& server, const bq::BlockRegistry& blocks, int minX, int minZ, int maxX, int maxZ)
{
    auto tree = [&](bq::Voxel v)
    {
        if (v.isEmpty()) return false;
        const std::string_view n = blocks.def(v.material()).name;
        return n == "log" || n.ends_with("_log") || n.find("leaves") != std::string_view::npos;
    };
    for (int x = minX; x <= maxX; ++x)
        for (int z = minZ; z <= maxZ; ++z)
            if (!server.world().columnReadyAt(static_cast<float>(x) + 0.5f, static_cast<float>(z) + 0.5f)) return std::nullopt;
    int cleared = 0;
    for (int x = minX; x <= maxX; ++x)
        for (int z = minZ; z <= maxZ; ++z)
        {
            for (int y = -16; y < 192; ++y)
                if (tree(server.world().voxelAt(x, y, z)))
                {
                    REQUIRE(server.debugSetVoxel(bq::sim::GameServer::kOverworld, {x, y, z}, bq::Voxel::air()));
                    ++cleared;
                }
        }
    return cleared;
}

} // namespace test
