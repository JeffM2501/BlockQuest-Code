#pragma once
// Loads the core content both Server and Client need at startup, through the VFS.
#include "bq/schema/Definitions.h"

#include <optional>
#include <string>
#include <vector>

namespace bq::vfs { class Vfs; }

namespace bq {

struct GameContent {
    GameConfig config;
    std::vector<BlockDef> blocks;
    std::vector<ItemDef> items;
    // Hash over every file under assets:/data, in path order. The server rejects clients whose
    // hash differs so both sides always run identical data definitions.
    u64 contentHash = 0;
    size_t dataFileCount = 0;
};

// Returns nullopt (with `error`) if game.json is missing or any definition file is invalid.
std::optional<GameContent> loadGameContent(const vfs::Vfs& vfs, std::string* error = nullptr);

} // namespace bq
